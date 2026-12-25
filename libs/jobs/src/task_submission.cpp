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
job_result scheduler::prepare_task(task_submission& prepared, job_label label, task_body body,
                                   std::span<const task_handle> prerequisites, job_options options,
                                   admission_lease reservation)
{
    if (label.name.empty() || !body)
    {
        return job_result::failure(
            job_failure{label.name.empty() ? job_errc::invalid_name : job_errc::invalid_callback});
    }

    for (const auto& handle : prerequisites)
    {
        if (!handle.state_ || handle.state_->owner.lock() != identity)
        {
            return job_result::failure(job_failure{job_errc::invalid_handle});
        }
    }

    const auto creator = current_thread_identity();
    if (creator == 0)
    {
        return job_result::failure(job_failure{job_errc::identity_exhausted});
    }

    {
        const scheduler_profile_scope measurement{profile.get(),
                                                  scheduler_metric::task_preparation};
        prepared.task = std::make_shared<task_state>();
        auto& task = prepared.task;
        // Charge partially prepared work before adopting payloads, labels or queue links.
        task->marker->admission = std::move(reservation);
        task->marker->task = task;
        task->name = std::move(label.name);
        task->category = std::move(label.category);
        task->body = std::move(body);
        task->owner = identity;
        task->runtime = weak_from_this();
        task->creator_thread = creator;
        task->options = std::move(options);
        if (!task->entry.emplace_back())
        {
            return job_result::failure(job_failure{job_errc::storage_exhausted});
        }
    }
    const auto& task = prepared.task;
    const scheduler_profile_scope measurement{profile.get(),
                                              scheduler_metric::prerequisite_preparation};
    if (prerequisites.empty())
    {
        return job_result::success();
    }

    if (prerequisites.size() == 1)
    {
        const auto& handle = prerequisites.front();
        prepared.single_dependency = handle.state_;
        if (!prepared.links.push_back({task, 0, {}}) ||
            !task->waits_for.push_back(handle.state_->marker))
        {
            return job_result::failure(job_failure{job_errc::storage_exhausted});
        }

        return job_result::success();
    }

    std::unordered_set<const task_state*> unique;
    for (const auto& handle : prerequisites)
    {
        if (unique.insert(handle.state_.get()).second)
        {
            if (!prepared.links.push_back({task, prepared.dependencies.size(), {}}) ||
                !task->waits_for.push_back(handle.state_->marker))
            {
                return job_result::failure(job_failure{job_errc::storage_exhausted});
            }

            prepared.dependencies.push_back(handle.state_);
        }
    }

    return job_result::success();
}

/// @brief Distinguish temporary admission pressure from permanent closure.
job_errc scheduler::capacity_refusal(bool attached)
{
    // Saturated retained handles can outlive shutdown. Only roots must stop retrying.
    if (!attached)
    {
        const std::lock_guard lock{mutex};
        if (!accepting)
        {
            return job_errc::stopped;
        }
    }

    return job_errc::capacity_exceeded;
}

/// @brief Prepare a direct task and publish its prerequisite links as one admission operation.
task_handle scheduler::submit_task(job_label label, task_body body,
                                   std::span<const task_handle> prerequisites,
                                   const std::shared_ptr<task_state>& parent, job_options options,
                                   std::shared_ptr<callback_mailbox> target)
{
    if (initialization_error)
    {
        return task_handle{*initialization_error};
    }

    const auto records = parent ? 2U : 1U;
    auto reservation = prerequisites.size() > std::numeric_limits<std::size_t>::max() - records
                           ? std::nullopt
                           : admission->try_reserve_direct(prerequisites.size() + records);
    if (!reservation)
    {
        return task_handle{capacity_refusal(static_cast<bool>(parent))};
    }

    task_submission prepared;
    const auto status = prepare_task(prepared, std::move(label), std::move(body), prerequisites,
                                     std::move(options), std::move(*reservation));
    if (const auto* error = status.error_if())
    {
        return task_handle{error->code};
    }

    prepared.task->creator = parent ? parent->id : 0;
    if (target)
    {
        prepared.task->notification = preparation_limit::allocate<notification_state>();
        if (!prepared.task->notification)
        {
            return task_handle{job_errc::storage_exhausted};
        }

        prepared.task->notification->target = std::move(target);
    }

    prepare_trace(prepared, parent);
    if (parent && !prepared.parent_edge.push_back(prepared.task->marker))
    {
        return task_handle{job_errc::storage_exhausted};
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
                    return task_handle{job_errc::wrong_thread};
                }

                for (const auto& prerequisite : prepared.prerequisites())
                {
                    if (reaches(prerequisite, parent.get()))
                    {
                        return task_handle{job_errc::dependency_cycle};
                    }
                }
            }
            else if (!accepting)
            {
                return task_handle{job_errc::stopped};
            }

            if (next_task_id == std::numeric_limits<std::uint64_t>::max())
            {
                return task_handle{job_errc::identity_exhausted};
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
        parent->waits_for.append(prepared.parent_edge);
    }

    task->submitted = task_clock::now();
    const auto dependencies = prepared.prerequisites();
    for (std::size_t index = 0; index < dependencies.size(); ++index)
    {
        const auto& prerequisite = dependencies[index];
        auto& links = prepared.links;
        if (terminal(prerequisite->status.load()))
        {
            if (!task->notification)
            {
                inherit_failure(*task, prerequisite, index, links.front().retired);
            }

            prepared.retired_links.take_front(links);
        }
        else
        {
            ++task->remaining;
            prerequisite->subscribers.take_front(links);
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
    task->skipped = static_cast<bool>(task->failure_source);
    task->queued = task_clock::now();
    task->status.store(job_status::ready);
    task->entry.front().task = task;
    enqueue_task(task);
}
} // namespace atlas::jobs::detail
