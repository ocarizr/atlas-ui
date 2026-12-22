/**
 * @file
 * @brief Terminal publication, deterministic failure inheritance and descendant joins.
 */

#include "execution_context.hpp"
#include "scheduler_state.hpp"

namespace atlas::jobs::detail
{
namespace
{
/// @brief Failure always takes precedence over cooperative cancellation.
bool cancelled_cause(const job_cause& cause) noexcept
{
    return cause.failure && cause.failure->code == job_errc::cancelled;
}

/// @brief No contributions remain. Release losing causes outside the publication lock.
void select_outcome(task_state& task)
{
    const auto& source = task.failure_source;
    if (!source)
    {
        return;
    }

    if (!task.outcome || (cancelled_cause(task.outcome) && !cancelled_cause(source->outcome)))
    {
        task.outcome = source->outcome;
    }
    else
    {
        task.failure_source.reset();
    }
}
} // namespace

/// @brief Finish task/ancestor joins and perform user cleanup and observation outside scheduler
/// locks.
void scheduler::complete_task(std::shared_ptr<task_state> task)
{
    while (task)
    {
        auto current = std::move(task);
        const auto parent_id = observer && current->parent ? current->parent->id : 0;
        // Keep the parent's payload alive until every child is terminal. User
        // cleanup runs outside scheduler locks and before publishing completion.
        select_outcome(*current);
        task_body retired;
        retired.swap(current->body);
        retired = {};
        if (current->scratch)
        {
            current->scratch_usage = current->scratch->statistics();
            current->scratch.reset();
        }

        {
            const std::lock_guard lock{mutex};
            task = finalize_task(current);
        }
        if (observer)
        {
            observe_task(current, parent_id);
        }

        current->subscribers.clear();
        current->retired_parent = {};
    }
}

/// @brief Merge prerequisite failure/cancellation without replacing an earlier stable real failure.
void scheduler::inherit_failure(task_state& destination, const std::shared_ptr<task_state>& source,
                                std::size_t order, retired_failure& retired)
{
    if (!source->outcome)
    {
        return;
    }

    const auto& previous = destination.failure_source;
    if (previous)
    {
        const bool cancelled = cancelled_cause(source->outcome);
        const bool earlier_cancelled = cancelled_cause(previous->outcome);
        if (cancelled == earlier_cancelled ? order >= destination.error_order : cancelled)
        {
            return;
        }
    }

    retired.source = std::move(destination.failure_source);
    destination.error_order = order;
    destination.failure_source = source->failure_source ? source->failure_source : source;
}

/// @brief Release successor prerequisite counts and retain deterministic failure selection.
void scheduler::publish_successors(const std::shared_ptr<task_state>& task)
{
    for (auto& link : task->subscribers)
    {
        const auto& successor = link.successor;
        if (!successor->notification)
        {
            inherit_failure(*successor, task, link.order, link.retired);
        }

        if (--successor->remaining == 0)
        {
            --waiting;
            queue_task(successor);
        }
    }
}

/// @brief Publish a task's immutable terminal result and release eligible dependents under the pool
/// lock.
std::shared_ptr<task_state> scheduler::finalize_task(const std::shared_ptr<task_state>& task)
{
    const scheduler_profile_scope measurement{profile.get(), scheduler_metric::completion};
    auto parent = std::move(task->parent);
    const auto now = task_clock::now();
    const auto nanoseconds = [](task_clock::duration duration)
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(duration);
    };
    task->timing = {nanoseconds(task->queued - task->submitted),
                    nanoseconds(task->started - task->queued),
                    (task->skipped || task->body_suppressed || task->delivery_abandoned())
                        ? std::chrono::nanoseconds::zero()
                        : nanoseconds(task->body_finished - task->started),
                    nanoseconds(now - task->body_finished), nanoseconds(now - task->submitted)};
    const auto outcome = task->skipped                    ? job_status::skipped
                         : cancelled_cause(task->outcome) ? job_status::cancelled
                         : task->outcome                  ? job_status::failed
                                                          : job_status::succeeded;
    if (task->trace)
    {
        finish_trace(*task, outcome, now);
    }

    --waiting;
    ++completed;
    if (observer)
    {
        ++observing;
    }

    failed += outcome == job_status::failed ? 1U : 0U;
    skipped += outcome == job_status::skipped ? 1U : 0U;
    cancelled += outcome == job_status::cancelled ? 1U : 0U;
    task->marker->terminal = true;
    task->waits_for.clear();
    task->status.store(outcome, std::memory_order_release);
    const auto ready_before = queue.size();
    publish_successors(task);
    notify_ready(queue.size() - ready_before);
    std::shared_ptr<task_state> next;
    if (parent)
    {
        const scheduler_profile_scope join_measurement{profile.get(),
                                                       scheduler_metric::parent_join};
        inherit_failure(*parent, task, task->child_order, task->retired_parent);
        if (--parent->unfinished == 0)
        {
            next = std::move(parent);
        }
    }

    // Child completion alone cannot satisfy a parent or idle wait. Mailbox
    // publication signals separately; every waiter on this task still wakes.
    notify_task(*task);
    notify_progress();

    return next;
}
} // namespace atlas::jobs::detail
