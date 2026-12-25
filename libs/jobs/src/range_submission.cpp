/** @file @brief Bounded stack preparation and prefix-preserving ready-child publication. */
#include "scheduler_state.hpp"
#include <algorithm>

namespace atlas::jobs::detail
{
namespace
{
/// @brief Keep a failed partially prepared record charged until all its owned members retire.
void prepare_ready_child(scheduler& runtime, task_submission& item, ready_task& request,
                         const std::shared_ptr<task_state>& parent)
{
    if (parent->options.cancellation.stop_requested())
    {
        throw job_cancelled{};
    }

    auto reservation = runtime.admission->reserve_direct(2);
    try
    {
        runtime.prepare_task(item, std::move(request.label), std::move(request.body), {},
                             parent->options);
    }
    catch (...)
    {
        // The caller owns item beyond this helper's scope. Transfer the charge
        // before the local lease unwinds if preparation already created its state.
        if (item.task)
        {
            item.task->marker->admission = std::move(reservation);
        }

        throw;
    }

    item.task->marker->admission = std::move(reservation);
    item.task->creator = parent->id;
    runtime.prepare_trace(item, parent);
    item.parent_edge.push_back(item.task->marker);
}
} // namespace

/// @brief Borrow immutable labels instead of retaining duplicate strings in a range payload.
std::pair<std::string_view, std::string_view> range_access::label(const job_context& context)
{
    const auto& task = context.checked_task();
    return {task.name, task.category};
}

/// @brief Validate the active scope once per group; the executor retains the runtime through join.
void range_access::submit(const job_context& context, std::size_t count,
                          const std::function<ready_task()>& next)
{
    const auto parent = context.active_task();
    auto runtime = context.scheduler_.lock();
    if (!runtime)
    {
        throw std::logic_error{"The job runtime is no longer available"};
    }

    while (count)
    {
        const auto size = std::min(count, ready_batch_capacity);
        runtime->submit_ready_batch(size, next, parent);
        count -= size;
    }
}

/// @brief Prepare outside the mutex, then publish the accepted prefix in original chunk order.
void scheduler::submit_ready_batch(std::size_t size, const std::function<ready_task()>& next,
                                   const std::shared_ptr<task_state>& parent)
{
    if (!parent || size > ready_batch_capacity || !next)
    {
        throw std::logic_error{"Invalid ready-child publication group"};
    }

    std::array<task_submission, ready_batch_capacity> prepared;
    std::size_t count = 0;
    bool exhausted = false;
    std::exception_ptr failure;
    try
    {
        // Label and callable construction share the same failure boundary as admission.
        // A failure publishes only the fully prepared prefix and never retries a child.
        while (count < size)
        {
            auto request = next();
            prepare_ready_child(*this, prepared[count], request, parent);
            ++count;
        }
    }
    catch (...)
    {
        failure = std::current_exception();
    }

    if (count)
    {
        const std::lock_guard lock{mutex};
        const auto ready_before = queue.size();
        {
            const scheduler_profile_scope measurement{profile.get(),
                                                      scheduler_metric::admission_validation};
            if (!parent->body_open)
            {
                throw std::logic_error{"The parent job body has already closed"};
            }

            for (std::size_t index = 0; index < count; ++index)
            {
                if (next_task_id == std::numeric_limits<std::uint64_t>::max())
                {
                    // Earlier prepared children must still run if identities exhaust mid-group.
                    exhausted = true;
                    break;
                }

                publish_task(prepared[index], parent);
            }
        }
        notify_ready(queue.size() - ready_before);
    }

    // User payload/error retirement follows the lock's lifetime, including failed preparation.
    if (exhausted)
    {
        throw std::overflow_error{"Task identities exhausted"};
    }

    if (failure)
    {
        std::rethrow_exception(failure);
    }
}
} // namespace atlas::jobs::detail
