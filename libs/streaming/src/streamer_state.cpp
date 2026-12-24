/** @file
 * @brief Ready-job dispatch, exact retirement and persistent disk acquisition.
 */
#include "streamer_state.hpp"
#include <atlas/diagnostics/instrumentation.hpp>
#include <ios>
#include <limits>
#include <stdexcept>

namespace atlas::streaming::detail
{
/// @brief Validate budgets and retain a client of the application-owned pool.
streamer_state::streamer_state(jobs::job_system& scheduler, asset_catalog assets,
                               streamer_limits budgets,
                               std::shared_ptr<std::pmr::memory_resource> resource,
                               std::unique_ptr<file_io> storage, diagnostics::services destinations)
    : jobs{scheduler}, destinations{std::move(destinations)}, dispatcher{scheduler.dispatcher()},
      catalog{std::move(assets)}, limits{budgets},
      memory{std::make_shared<buffer_memory>(resource)},
      bundle_memory{std::make_shared<buffer_memory>(std::move(resource))}, files{std::move(storage)}
{
    if (limits.max_read_bytes == 0 || limits.max_pending_requests == 0 ||
        limits.max_resident_bytes == 0 || limits.max_io_requests == 0 ||
        limits.copy_grain_bytes == 0 || limits.copy_grain_bytes % 64 != 0 ||
        limits.max_read_bytes >
            static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max()))
    {
        throw std::invalid_argument{
            "Streamer limits must be positive, representable and use cache-line grains"};
    }

    if (!files)
    {
        files = make_file_io();
    }
}

/// @brief Release internal ownership and retire admission before signaling the ticket.
void streamer_state::retire(const std::shared_ptr<read_operation>& operation,
                            const std::exception_ptr& failure, bool read_failed)
{
    auto& outcome = operation->signal->outcome;
    if (outcome.delivery == delivery_status::invalid_ticket)
    {
        outcome.delivery = delivery_status::dispatch_rejected;
        outcome.delivery_error = jobs::job_failure{jobs::job_errc::delivery_failed};
    }

    if (failure || read_failed)
    {
        diagnostics::write(destinations, diagnostics::log_level::warning, "streaming",
                           "Read or delivery failed or was cancelled");
    }

#if ATLAS_PROFILING_ENABLED
    if (destinations.profile)
    {
        diagnostics::event_context context;
        context.result = failure || read_failed ? "failed_or_cancelled" : "succeeded";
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
    failed += static_cast<std::size_t>(read_failed || static_cast<bool>(failure));
    if (failure)
    {
        operation->finished.set_exception(failure);
    }
    else
    {
        operation->finished.set_value();
    }

    lock.unlock();
    operation->signal->notify();
    lock.lock();
    --notifying;
    idle.notify_all();
}

/// @brief Invoke a consumer once on a CPU worker, then release result ownership before retirement.
void streamer_state::deliver(const std::shared_ptr<read_operation>& operation, acquisition result)
{
    const diagnostics::operation_scope scope{destinations, {"read.deliver", "streaming.cpu"}};
    if (operation->options.cancellation.stop_requested())
    {
        operation->failure_code = read_errc::cancelled;
        result = std::make_exception_ptr(jobs::job_cancelled{});
    }

    const bool read_failed = std::holds_alternative<std::exception_ptr>(result);
    auto& outcome = operation->signal->outcome;
    outcome.delivery = delivery_status::delivered;
    if (read_failed)
    {
        outcome.failure = operation->failure_code;
    }

    std::exception_ptr failure;
    try
    {
        const auto delivered = operation->completion(
            read_failed ? read_result{read_failure{operation->failure_code, std::move(result)}}
                        : read_result{std::move(std::get<0>(result))});
        if (const auto* error = delivered.error_if())
        {
            outcome.delivery = delivery_status::callback_failed;
            outcome.delivery_error = *error;
        }
    }
    catch (...)
    {
        failure = std::current_exception();
        outcome.delivery = delivery_status::callback_failed;
        outcome.delivery_error = jobs::job_failure{jobs::job_errc::legacy_exception};
    }

    retire(operation, failure, read_failed || !outcome.delivered());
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
    const bool acquisition_failed = prepared && !std::get_if<0>(&*prepared);
    try
    {
        dispatcher.with_options({operation->options.priority})
            .run(jobs::job_label{"stream.read", "streaming"},
                 ready_work{shared_from_this(), operation, std::move(prepared)},
                 [](jobs::job_context& context, ready_work& work)
                 {
                     if (work.operation->bundle_owner || (work.operation->bundle && !work.prepared))
                     {
                         work.state->continue_bundle(work.operation, std::move(work.prepared));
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
    }
    catch (...)
    {
        prepared.reset();
        const auto& owner = operation->bundle_owner ? operation->bundle_owner : operation;
        if (operation->options.cancellation.stop_requested())
        {
            owner->signal->outcome.failure = read_errc::cancelled;
        }
        else if (acquisition_failed)
        {
            owner->signal->outcome.failure = operation->failure_code;
        }

        if (operation->bundle_owner)
        {
            operation->reservation.reset();
            retire(operation->bundle_owner, std::current_exception(), true);
        }
        else
        {
            retire(operation, std::current_exception(), true);
        }
    }
}

} // namespace atlas::streaming::detail
