/** @file
 * @brief Logical read admission, persistent I/O ownership and draining lifecycle.
 */
#include "streamer_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/instrumentation.hpp>
#include <atlas/jobs/execution.hpp>
#include <atlas/streaming/asset_streamer.hpp>
#include <stdexcept>
#include <thread>

namespace atlas::streaming
{
/// @brief Lifecycle owner; native handles and CPU jobs retain only shared execution state.
struct asset_streamer::impl
{
    /// @brief Validate state before creating the one persistent blocking-storage thread.
    impl(jobs::job_system& jobs, asset_catalog catalog, streamer_limits limits,
         std::shared_ptr<std::pmr::memory_resource> buffers, diagnostics::services destinations)
        : state{std::make_shared<detail::streamer_state>(jobs, std::move(catalog), limits,
                                                         std::move(buffers), nullptr,
                                                         std::move(destinations))},
          io{[shared = state]
             {
                 shared->run_io();
             }}
    {
    }

    /// @brief Shared execution state retained by accepted work.
    std::shared_ptr<detail::streamer_state> state;
    /// @brief Coordinator responsible for stopping external producers and draining.
    const std::thread::id coordinator{std::this_thread::get_id()};
    /// @brief Persistent disk-I/O owner; CPU workers never perform blocking file acquisition.
    std::jthread io;
};

/// @brief Construct with an application-owned pool and an optional reusable payload allocator.
asset_streamer::asset_streamer(jobs::job_system& jobs, asset_catalog catalog,
                               streamer_limits limits,
                               std::shared_ptr<std::pmr::memory_resource> buffers,
                               const diagnostics::services& destinations)
{
    jobs::require_coordinator_thread();
    const diagnostics::operation_scope scope{destinations,
                                             {"streamer.initialize", "streaming.cpu"}};
    impl_ =
        std::make_unique<impl>(jobs, std::move(catalog), limits, std::move(buffers), destinations);
    diagnostics::write(destinations, diagnostics::log_level::info, "streaming",
                       "Streamer initialized");
}

/// @brief Drain on the creating coordinator; misuse cannot safely destroy live I/O state.
asset_streamer::~asset_streamer()
{
    try
    {
        shutdown();
    }
    catch (...)
    {
        std::terminate();
    }
}

/// @brief Reserve request and payload budgets before making work visible to storage or CPU workers.
read_ticket asset_streamer::read(read_request request, read_completion completion,
                                 read_options options)
{
    return submit(std::move(request), std::move(completion), std::move(options), std::nullopt);
}

/// @brief Admit one exact logical result for a validated chunk window.
read_ticket asset_streamer::read_bundle(read_request request,
                                        std::span<const detail::bundle_chunk> chunks,
                                        read_completion completion, read_options options)
{
    return submit(std::move(request), std::move(completion), std::move(options), chunks);
}

/// @brief Use the same admission for raw and chunked requests, with independent temporary quotas.
read_ticket asset_streamer::submit(read_request request, read_completion completion,
                                   read_options options,
                                   std::optional<std::span<const detail::bundle_chunk>> chunks)
{
    const diagnostics::operation_scope scope{impl_->state->destinations,
                                             {"read.admit", "streaming.cpu"}};
    if (!completion)
    {
        throw std::invalid_argument{"An asset read needs a completion callback"};
    }

    if (request.size > impl_->state->limits.max_read_bytes)
    {
        throw std::length_error{"Asset read exceeds the configured byte limit"};
    }

    auto operation = std::make_shared<detail::read_operation>();
#if ATLAS_PROFILING_ENABLED
    if (impl_->state->destinations.profile)
    {
        operation->submitted = diagnostics::profiler::clock::now();
        operation->submitting_thread = std::this_thread::get_id();
    }
#endif
    operation->request = std::move(request);
    operation->completion = std::move(completion);
    operation->options = std::move(options);
    auto finished = operation->ticket();
    auto& state = *impl_->state;
    bool file = false;
    std::exception_ptr storage_failure;
    {
        const std::lock_guard lock{state.mutex};
        if (!state.accepting)
        {
            throw std::logic_error{"The asset streamer is shutting down"};
        }

        if (state.pending == state.limits.max_pending_requests)
        {
            throw std::overflow_error{"The asset streamer request budget is exhausted"};
        }

        operation->reservation = detail::reserve_buffer(state.memory, operation->request.size,
                                                        state.limits.max_resident_bytes);
        const auto source = state.catalog.find(operation->request.asset_id);
        if (chunks)
        {
            std::size_t temporary = 0;
            for (const auto& chunk : *chunks)
            {
                temporary = std::max(temporary, chunk.temporary_size());
            }

            operation->bundle = std::make_unique<detail::bundle_read>(*chunks);
            if (temporary)
            {
                operation->bundle->temporary = detail::reserve_buffer(
                    state.bundle_memory, temporary, state.limits.max_bundle_temporary_bytes);
            }
        }

        file = chunks ? !chunks->empty()
                      : source != state.catalog.end() &&
                            !std::holds_alternative<memory_asset>(source->second);
        if (file)
        {
            storage_failure = state.storage_failure;
            if (!storage_failure)
            {
                operation->cancellation_wakeup.emplace(operation->options.cancellation,
                                                       detail::io_wakeup{impl_->state});
                state.queue.push_back(chunks ? detail::bundle_transfer(operation) : operation);
            }
        }

        state.bundle_pending += static_cast<std::size_t>(chunks.has_value());
        ++state.pending;
    }
    if (storage_failure)
    {
        state.schedule(operation, storage_failure);
    }
    else if (file)
    {
        state.files->wake();
    }
    else
    {
        state.schedule(operation);
    }

    return finished;
}

/// @brief Read admission/terminal counters under their lock and byte/copy counters atomically.
streamer_statistics asset_streamer::statistics() const
{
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
void asset_streamer::shutdown()
{
    jobs::require_coordinator_thread();
    const diagnostics::operation_scope scope{impl_->state->destinations,
                                             {"streamer.shutdown", "streaming.cpu_wait"}};
    if (std::this_thread::get_id() != impl_->coordinator)
    {
        throw std::logic_error{"Only the creating coordinator may shut down the streamer"};
    }

    auto& state = *impl_->state;
    {
        const std::lock_guard lock{state.mutex};
        state.accepting = false;
    }
    state.files->wake();
    if (impl_->io.joinable())
    {
        impl_->io.join();
    }

    std::unique_lock lock{state.mutex};
    state.idle.wait(lock,
                    [&state]
                    {
                        return state.pending == 0 && state.notifying == 0;
                    });
    lock.unlock();
    diagnostics::write(state.destinations, diagnostics::log_level::info, "streaming",
                       "Streamer drained");
}
} // namespace atlas::streaming
