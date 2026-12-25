/** @file @brief Bounded stack preparation and prefix-preserving ready-child publication. */
#include "scheduler_state.hpp"
#include <algorithm>

namespace atlas::jobs::detail
{
namespace
{
/// @brief Keep a failed partially prepared record charged until all its owned members retire.
job_result prepare_ready_child(scheduler& runtime, task_submission& item, ready_task& request,
                               const std::shared_ptr<task_state>& parent)
{
    if (parent->options.cancellation.stop_requested())
    {
        return job_result::failure(job_failure{job_errc::cancelled});
    }

    auto reservation = runtime.admission->try_reserve_direct(2);
    if (!reservation)
    {
        return job_result::failure(job_failure{job_errc::capacity_exceeded});
    }

    auto status = runtime.prepare_task(item, std::move(request.label), std::move(request.body), {},
                                       parent->options, std::move(*reservation));
    if (!status.has_value())
    {
        return status;
    }

    item.task->creator = parent->id;
    runtime.prepare_trace(item, parent);
    if (!item.parent_edge.push_back(item.task->marker))
    {
        return job_result::failure(job_failure{job_errc::storage_exhausted});
    }

    return job_result::success();
}
} // namespace

/// @brief Borrow immutable labels instead of retaining duplicate strings in a range payload.
std::pair<std::string_view, std::string_view> range_access::label(const job_context& context)
{
    if (const auto* task = context.current())
    {
        return {task->name, task->category};
    }

    return {};
}

/// @brief Validate the active scope once per group; the executor retains the runtime through join.
job_result range_access::submit(const job_context& context, std::size_t count,
                                const std::function<ready_task()>& next)
{
    const auto parent = context.active_task();
    auto runtime = context.scheduler_.lock();
    if (!runtime)
    {
        return job_result::failure(job_failure{job_errc::stopped});
    }

    while (count)
    {
        const auto size = std::min(count, ready_batch_capacity);
        auto result = runtime->submit_ready_batch(size, next, parent);
        if (!result.has_value())
        {
            return result;
        }

        count -= size;
    }

    return job_result::success();
}

/// @brief Prepare outside the mutex, then publish the accepted prefix in original chunk order.
job_result scheduler::submit_ready_batch(std::size_t size, const std::function<ready_task()>& next,
                                         const std::shared_ptr<task_state>& parent)
{
    if (!parent || size > ready_batch_capacity || !next)
    {
        return job_result::failure(job_failure{job_errc::invalid_range});
    }

    std::array<task_submission, ready_batch_capacity> prepared;
    std::size_t count = 0;
    bool exhausted = false;
    job_cause deferred;
    {
        // Label and callable construction share the same failure boundary as admission.
        // A failure publishes only the fully prepared prefix and never retries a child.
        while (count < size)
        {
            auto request = next();
            const auto result = prepare_ready_child(*this, prepared[count], request, parent);
            if (const auto* rejected = result.error_if())
            {
                deferred.failure = *rejected;
                break;
            }

            ++count;
        }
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
                return job_result::failure(job_failure{job_errc::invalid_handle});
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
        return job_result::failure(job_failure{job_errc::identity_exhausted});
    }

    return deferred.result();
}
} // namespace atlas::jobs::detail
