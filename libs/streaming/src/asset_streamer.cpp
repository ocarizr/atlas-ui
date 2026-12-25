/** @file
 * @brief Logical read admission, persistent I/O ownership and draining lifecycle.
 */
#include "streamer_state.hpp"
#include <atlas/diagnostics/services.hpp>
#include <atlas/jobs/execution.hpp>
#include <atlas/streaming/asset_streamer.hpp>
#include <thread>
#include <threads.h>

namespace atlas::streaming
{
/// @brief Lifecycle owner; native handles and CPU jobs retain only shared execution state.
struct asset_streamer::impl
{
    /// @brief Validate state before creating the one persistent blocking-storage thread.
    impl(jobs::job_system& jobs, asset_catalog catalog, streamer_limits limits,
         buffer_provider buffers, diagnostics::services destinations)
        : state{std::make_shared<detail::streamer_state>(jobs, std::move(catalog), limits,
                                                         std::move(buffers), nullptr,
                                                         std::move(destinations))}
    {
        if (!state->accepting || !state->files)
        {
            return;
        }

        const auto run = [](void* value)
        {
            static_cast<detail::streamer_state*>(value)->run_io();
            return 0;
        };
        started = thrd_create(&io, run, state.get()) == thrd_success;
        running = started;
    }

    /// @brief Called only during shutdown or owner destruction.
    void join() noexcept
    {
        if (running)
        {
            thrd_join(io, nullptr);
            running = false;
        }
    }

    /// @brief Shared execution state retained by accepted work.
    std::shared_ptr<detail::streamer_state> state;
    /// @brief Coordinator responsible for stopping external producers and draining.
    const std::thread::id coordinator{std::this_thread::get_id()};
    /// @brief Persistent disk-I/O owner; CPU workers never perform blocking file acquisition.
    thrd_t io{};
    bool started{}; ///< Thread creation succeeded.
    bool running{}; ///< Join is still required.
};

/// @brief Construct with an application-owned pool and an optional reusable payload allocator.
asset_streamer::asset_streamer(jobs::job_system& jobs, asset_catalog catalog,
                               streamer_limits limits, buffer_provider buffers,
                               const diagnostics::services& destinations)
{
    diagnostics::operation_measurement scope{destinations,
                                             {"streamer.initialize", "streaming.cpu"}};
    impl_ =
        std::make_unique<impl>(jobs, std::move(catalog), limits, std::move(buffers), destinations);
    if (!valid())
    {
        scope.fail();
        return;
    }

    diagnostics::write(destinations, diagnostics::log_level::info, "streaming",
                       "Streamer initialized");
}

/// @brief Drain on the creating coordinator; misuse cannot safely destroy live I/O state.
asset_streamer::~asset_streamer()
{
    if (valid() && !shutdown())
    {
        // A misplaced owner must still wake the I/O thread before its join.
        auto& state = *impl_->state;
        {
            const std::lock_guard lock{state.mutex};
            state.accepting = false;
        }
        state.files->wake();
        impl_->join();
    }
}

/// @brief Report whether startup admitted the catalog, limits and storage backend.
bool asset_streamer::valid() const noexcept
{
    return impl_->started;
}

/// @brief Check admission independently from subsequent read and delivery outcomes.
read_admission asset_streamer::try_read(read_request request, read_completion completion,
                                        read_options options)
{
    return submit(std::move(request), std::move(completion), std::move(options), std::nullopt);
}

/// @brief Return a ticket for existing direct-returning consumers.
read_ticket asset_streamer::read(read_request request, read_completion completion,
                                 read_options options)
{
    return ticket_for(try_read(std::move(request), std::move(completion), std::move(options)));
}

/// @brief Forward a raw or logical request to the shared admission owner.
read_admission asset_streamer::submit(read_request request, read_completion completion,
                                      read_options options,
                                      std::optional<std::span<const detail::bundle_chunk>> chunks)
{
    if (!valid())
    {
        return read_admission::failure(admission_errc::closed);
    }

    return impl_->state->admit(std::move(request), std::move(completion), std::move(options),
                               chunks);
}

/// @brief Preserve direct-ticket failure categories after all reservations are released.
read_ticket asset_streamer::ticket_for(read_admission admitted)
{
    if (auto* ticket = admitted.value_if())
    {
        return std::move(*ticket);
    }

    return read_ticket{*admitted.error_if()};
}

/// @brief Read admission/terminal counters under their lock and byte/copy counters atomically.
streamer_statistics asset_streamer::statistics() const
{
    if (!valid())
    {
        return {};
    }

    auto& state = *impl_->state;
    const std::lock_guard lock{state.mutex};
    const auto io = state.files->statistics();
    return {state.pending,
            state.memory->resident.load(),
            state.memory->peak.load(),
            state.serial_copies.load(),
            state.parallel_copies.load(),
            state.completed,
            state.failed,
            state.io_in_flight.load(),
            state.peak_io_in_flight.load(),
            io.cancellation_requests,
            io.cancellation_races,
            io.cancellation_errors,
            state.bundle_memory->resident.load(),
            state.bundle_memory->peak.load()};
}

/// @brief Close admission, join storage and wait only on the coordinator for accepted deliveries.
bool asset_streamer::shutdown()
{
    diagnostics::operation_measurement scope{impl_->state->destinations,
                                             {"streamer.shutdown", "streaming.cpu_wait"}};
    if (!valid() || !jobs::is_coordinator_thread() ||
        std::this_thread::get_id() != impl_->coordinator)
    {
        scope.fail();
        return false;
    }

    auto& state = *impl_->state;
    {
        const std::lock_guard lock{state.mutex};
        state.accepting = false;
    }
    state.files->wake();
    impl_->join();

    std::unique_lock lock{state.mutex};
    state.idle.wait(lock,
                    [&state]
                    {
                        return state.pending == 0 && state.notifying == 0;
                    });
    lock.unlock();
    diagnostics::write(state.destinations, diagnostics::log_level::info, "streaming",
                       "Streamer drained");
    return true;
}
} // namespace atlas::streaming
