/** @file
 * @brief Ready-job dispatch, exact retirement and persistent disk acquisition.
 */
#include "streamer_state.hpp"
#include <atlas/diagnostics/services.hpp>
#include <atlas/jobs/execution.hpp>
#include <ios>
#include <limits>
#include <stdexcept>

namespace atlas::streaming::detail
{
/// @brief Validate budgets and retain a client of the application-owned pool.
streamer_state::streamer_state(jobs::job_system& scheduler, asset_catalog assets,
                               streamer_limits budgets, buffer_provider resource,
                               std::unique_ptr<file_io> storage, diagnostics::services destinations)
    : jobs{scheduler}, destinations{std::move(destinations)}, dispatcher{scheduler.dispatcher()},
      catalog{std::move(assets)}, limits{budgets},
      memory{std::make_shared<buffer_memory>(resource)},
      bundle_memory{std::make_shared<buffer_memory>(std::move(resource))}, files{std::move(storage)}
{
    if (!jobs::is_coordinator_thread() || limits.max_read_bytes == 0 ||
        limits.max_pending_requests == 0 || limits.max_resident_bytes == 0 ||
        limits.max_io_requests == 0 || limits.copy_grain_bytes == 0 ||
        limits.copy_grain_bytes % 64 != 0 ||
        limits.max_read_bytes >
            static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max()))
    {
        accepting = false;
        return;
    }

    if (!files)
    {
        files = make_file_io();
    }
}

/// @brief Release internal ownership and retire admission before signaling the ticket.
void streamer_state::retire(const std::shared_ptr<read_operation>& operation)
{
    const auto& outcome = operation->signal->outcome;
    const bool read_failed = outcome.failure.has_value() || !outcome.delivered();
    if (read_failed)
    {
        diagnostics::write(destinations, diagnostics::log_level::warning, "streaming",
                           "Read or delivery failed or was cancelled");
    }

#if ATLAS_PROFILING_ENABLED
    if (destinations.profile)
    {
        diagnostics::event_context context;
        context.result = read_failed ? "failed_or_cancelled" : "succeeded";
        (void)destinations.profile->duration(
            "read.lifetime", "streaming.async", operation->submitted,
            diagnostics::profiler::clock::now(), context, operation->submitting_thread);
    }
#endif
    const bool bundle = static_cast<bool>(operation->bundle);
    operation->bundle.reset();
    operation->reservation.reset();
    operation->completion = {};
    std::unique_lock lock{mutex};
    if (bundle)
    {
        --bundle_pending;
        files->wake();
    }

    --pending;
    ++completed;
    ++notifying;
    failed += static_cast<std::size_t>(read_failed);
    {
        const std::lock_guard publish{operation->signal->mutex};
        operation->signal->ready.store(true, std::memory_order_release);
    }
    lock.unlock();
    operation->signal->finished.notify_all();
    operation->signal->notify();
    lock.lock();
    --notifying;
    idle.notify_all();
}

/// @brief Invoke a consumer once on a CPU worker, then release result ownership before retirement.
void streamer_state::deliver(const std::shared_ptr<read_operation>& operation, acquisition result)
{
    diagnostics::operation_measurement scope{destinations, {"read.deliver", "streaming.cpu"}};
    if (operation->options.cancellation.stop_requested())
    {
        result = read_failure{read_errc::cancelled};
    }

    const auto* acquisition_error = std::get_if<read_failure>(&result);
    const bool read_failed = acquisition_error != nullptr;
    auto& outcome = operation->signal->outcome;
    outcome.delivery = delivery_status::delivered;
    if (read_failed)
    {
        outcome.failure = acquisition_error->code;
    }

    {
        const auto delivered = operation->completion(std::move(result));
        if (const auto* error = delivered.error_if())
        {
            scope.fail();
            outcome.delivery = delivery_status::callback_failed;
            outcome.delivery_error = *error;
        }
    }

    retire(operation);
}

/// @brief Use explicit retained input and a capture-free callback; cancellation never suppresses
/// cleanup.
void streamer_state::schedule(const std::shared_ptr<read_operation>& operation,
                              std::optional<acquisition> prepared)
{
    /// @brief Owned input retained until ready delivery or the memory-copy parent joins.
    struct ready_work
    {
        /// @brief Shared streamer execution state.
        std::shared_ptr<streamer_state> state;
        /// @brief Accepted operation and its completion observer.
        std::shared_ptr<read_operation> operation;
        /// @brief Bytes/error acquired off the CPU pool, or no value for memory work.
        std::optional<acquisition> prepared;
    };

    // A ready storage failure still belongs to the logical read if dispatch later fails.
    std::optional<read_errc> acquisition_failure;
    if (prepared && std::holds_alternative<read_failure>(*prepared))
    {
        acquisition_failure = std::get<read_failure>(*prepared).code;
    }

    jobs::job_failure refusal{jobs::job_errc::delivery_failed};
    {
        const auto task =
            dispatcher.with_options({operation->options.priority})
                .try_run(jobs::job_label{"stream.read", "streaming"},
                         ready_work{shared_from_this(), operation, std::move(prepared)},
                         [](jobs::job_context& context, ready_work& work)
                         {
                             if (work.operation->bundle_owner ||
                                 (work.operation->bundle && !work.prepared))
                             {
                                 work.state->continue_bundle(work.operation,
                                                             std::move(work.prepared));
                             }
                             else if (work.prepared)
                             {
                                 work.state->deliver(work.operation, std::move(*work.prepared));
                             }
                             else
                             {
                                 work.state->read_memory(context, work.operation);
                             }
                         });
        const auto admitted = task.admission();
        if (admitted.has_value())
        {
            return;
        }

        refusal = *admitted.error_if();
    }
    const auto& owner = operation->bundle_owner ? operation->bundle_owner : operation;
    auto& outcome = owner->signal->outcome;
    outcome.delivery = delivery_status::dispatch_rejected;
    outcome.delivery_error = refusal;
    outcome.failure = operation->options.cancellation.stop_requested() ? read_errc::cancelled
                                                                       : acquisition_failure;
    if (operation->bundle_owner)
    {
        operation->reservation.reset();
    }

    retire(owner);
}
} // namespace atlas::streaming::detail
