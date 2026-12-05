/**
 * @file
 * @brief Validated task admission with prepared dependency publication storage.
 */

#include "callback_mailbox.hpp"
#include "execution_context.hpp"
#include "scheduler_state.hpp"

#include <unordered_set>

namespace atlas::jobs::detail
{
namespace
{
/// @brief Traverse weak dependency markers to reject a cycle without reviving retired user state.
bool reaches(const std::shared_ptr<task_state>& start, const task_state* target)
{
    std::vector<std::shared_ptr<task_state>> pending{start};
    std::unordered_set<const task_state*> visited;
    while (!pending.empty())
    {
        auto node = std::move(pending.back());
        pending.pop_back();
        if (node.get() == target)
        {
            return true;
        }

        if (terminal(node->status.load()) || !visited.insert(node.get()).second)
        {
            continue;
        }

        for (const auto& edge : node->waits_for)
        {
            if (!edge->terminal)
            {
                if (auto prerequisite = edge->task.lock())
                {
                    pending.push_back(std::move(prerequisite));
                }
            }
        }
    }

    return false;
}
} // namespace

/// @brief Validate direct-task inputs and allocate publication storage before taking the commit
/// lock.
void scheduler::prepare_task(task_submission& prepared, job_label label, task_body body,
                             std::span<const task_handle> prerequisites, job_options options)
{
    if (label.name.empty() || !body)
    {
        throw std::invalid_argument{"A task needs a nonempty name and function"};
    }

    {
        const scheduler_profile_scope measurement{profile.get(),
                                                  scheduler_metric::task_preparation};
        prepared.task = std::make_shared<task_state>();
        auto& task = prepared.task;
        task->marker->task = task;
        task->name = std::move(label.name);
        task->category = std::move(label.category);
        task->body = std::move(body);
        task->owner = identity;
        task->runtime = weak_from_this();
        task->creator_thread = current_thread_identity();
        task->options = std::move(options);
        if (task->options.cancellation.stop_possible())
        {
            task->cancellation_error = std::make_exception_ptr(job_cancelled{});
        }

        task->entry.emplace_back();
    }
    const auto& task = prepared.task;
    const scheduler_profile_scope measurement{profile.get(),
                                              scheduler_metric::prerequisite_preparation};
    if (prerequisites.empty())
    {
        return;
    }

    prepared.links.emplace();
    prepared.retired_links.emplace();

    if (prerequisites.size() == 1)
    {
        const auto& handle = prerequisites.front();
        if (!handle.state_ || handle.state_->owner.lock() != identity)
        {
            throw std::invalid_argument{"Prerequisites must be valid tasks from this runtime"};
        }

        prepared.single_dependency = handle.state_;
        prepared.links->push_back({task, 0, {}});
        task->waits_for.push_back(handle.state_->marker);
        return;
    }

    std::unordered_set<const task_state*> unique;
    for (const auto& handle : prerequisites)
    {
        if (!handle.state_ || handle.state_->owner.lock() != identity)
        {
            throw std::invalid_argument{"Prerequisites must be valid tasks from this runtime"};
        }

        if (unique.insert(handle.state_.get()).second)
        {
            prepared.links->push_back({task, prepared.dependencies.size(), {}});
            prepared.dependencies.push_back(handle.state_);
            task->waits_for.push_back(handle.state_->marker);
        }
    }
}

/// @brief Prepare a direct task and publish its prerequisite links as one admission operation.
task_handle scheduler::submit_task(job_label label, task_body body,
                                   std::span<const task_handle> prerequisites,
                                   const std::shared_ptr<task_state>& parent, job_options options,
                                   std::shared_ptr<callback_mailbox> target)
{
    if (prerequisites.size() > std::numeric_limits<std::size_t>::max() - (parent ? 2U : 1U))
    {
        throw job_capacity_exceeded{};
    }

    auto reservation = admission->reserve(prerequisites.size() + (parent ? 2U : 1U));
    task_submission prepared;
    prepare_task(prepared, std::move(label), std::move(body), prerequisites, std::move(options));
    prepared.task->admission = reservation;
    prepared.task->marker->admission = std::move(reservation);
    prepared.task->creator = parent ? parent->id : 0;
    if (target)
    {
        prepared.task->notification = std::make_unique<notification_state>();
        prepared.task->notification->target = std::move(target);
        prepared.task->notification->delivery_error = std::make_exception_ptr(
            std::runtime_error{"Callback owner thread exited before delivery"});
    }

    prepare_trace(prepared, parent);
    if (parent)
    {
        prepared.parent_edge.emplace();
        prepared.parent_edge->push_back(prepared.task->marker);
    }

    {
        const std::lock_guard lock{mutex};
        {
            const scheduler_profile_scope measurement{profile.get(),
                                                      scheduler_metric::admission_validation};
            if (parent)
            {
                if (!parent->body_open)
                {
                    throw std::logic_error{"The parent job body has already closed"};
                }

                for (const auto& prerequisite : prepared.prerequisites())
                {
                    if (reaches(prerequisite, parent.get()))
                    {
                        throw std::invalid_argument{
                            "Child dependency would create a completion cycle"};
                    }
                }
            }
            else if (!accepting)
            {
                throw std::logic_error{"The job system is shutting down"};
            }

            if (next_task_id == std::numeric_limits<std::uint64_t>::max())
            {
                throw std::overflow_error{"Task identities exhausted"};
            }
        }
        const auto ready_before = queue.size();
        publish_task(prepared, parent);
        notify_ready(queue.size() - ready_before);
    }
    return task_handle{std::move(prepared.task)};
}

/// @brief Commit a prepared task and its dependencies while preserving parent join accounting.
void scheduler::publish_task(task_submission& prepared, const std::shared_ptr<task_state>& parent)
{
    // Storage and cycle checks are complete: publication cannot allocate.
    const auto& task = prepared.task;
    task->id = next_task_id++;
    if (task->trace)
    {
        if (trace_admitted < trace_capacity)
        {
            ++trace_admitted;
        }
        else
        {
            ++trace_dropped;
            task->trace.reset();
        }
    }

    if (parent)
    {
        task->parent = parent;
        task->child_order = parent->next_child++;
        ++parent->unfinished;
        parent->waits_for.splice(parent->waits_for.end(), *prepared.parent_edge);
    }

    task->submitted = task_clock::now();
    const auto dependencies = prepared.prerequisites();
    for (std::size_t index = 0; index < dependencies.size(); ++index)
    {
        const auto& prerequisite = dependencies[index];
        auto& links = *prepared.links;
        if (terminal(prerequisite->status.load()))
        {
            if (!task->notification)
            {
                inherit_failure(*task, prerequisite, index, links.front().retired);
            }

            auto& retired = *prepared.retired_links;
            retired.splice(retired.end(), links, links.begin());
        }
        else
        {
            ++task->remaining;
            prerequisite->subscribers.splice(prerequisite->subscribers.end(), links, links.begin());
        }
    }

    ++submitted;
    if (task->remaining == 0)
    {
        queue_task(task);
    }
    else
    {
        ++waiting;
    }
}

/// @brief Under mutex, mark and enqueue eligible work; callers signal the shared publication group.
void scheduler::queue_task(const std::shared_ptr<task_state>& task)
{
    const scheduler_profile_scope measurement{profile.get(), scheduler_metric::ready_publication};
    task->skipped = static_cast<bool>(task->inherited_error);
    task->queued = task_clock::now();
    task->status.store(job_status::ready);
    task->entry.front().task = task;
    enqueue_task(task);
}
} // namespace atlas::jobs::detail
