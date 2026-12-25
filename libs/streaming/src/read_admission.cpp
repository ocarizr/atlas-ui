/** @file @brief Atomic admission of memory, loose file and bundled reads. */
#include "streamer_state.hpp"
#include <algorithm>

namespace atlas::streaming::detail
{
namespace
{
/// @brief One logical read reuses a single temporary reservation for all its transfers.
bool prepare_bundle(streamer_state& state, read_operation& operation,
                    std::span<const bundle_chunk> chunks)
{
    std::size_t temporary = 0;
    for (const auto& chunk : chunks)
    {
        temporary = std::max(temporary, chunk.temporary_size());
    }

    operation.bundle = std::make_unique<bundle_read>(chunks);
    if (!temporary)
    {
        return true;
    }

    operation.bundle->temporary =
        reserve_buffer(state.bundle_memory, temporary, state.limits.max_bundle_temporary_bytes);
    return static_cast<bool>(operation.bundle->temporary);
}
} // namespace

/// @brief Check both byte quotas before publishing work to storage or CPU workers.
read_admission streamer_state::admit(read_request request, read_completion completion,
                                     read_options options,
                                     std::optional<std::span<const bundle_chunk>> chunks)
{
    diagnostics::operation_measurement scope{destinations, {"read.admit", "streaming.cpu"}};
    const auto reject = [&](admission_errc code)
    {
        scope.fail();
        return read_admission::failure(code);
    };
    if (!completion)
    {
        return reject(admission_errc::missing_completion);
    }

    if (request.size > limits.max_read_bytes)
    {
        return reject(admission_errc::read_limit);
    }

    auto operation = std::make_shared<read_operation>();
#if ATLAS_PROFILING_ENABLED
    if (destinations.profile)
    {
        operation->submitted = diagnostics::profiler::clock::now();
        operation->submitting_thread = std::this_thread::get_id();
    }
#endif
    operation->request = std::move(request);
    operation->completion = std::move(completion);
    operation->options = std::move(options);
    auto finished = operation->ticket();
    bool file = false;
    std::optional<acquisition> prepared;
    {
        const std::lock_guard lock{mutex};
        if (!accepting)
        {
            return reject(admission_errc::closed);
        }

        if (pending == limits.max_pending_requests)
        {
            return reject(admission_errc::request_limit);
        }

        operation->reservation =
            reserve_buffer(memory, operation->request.size, limits.max_resident_bytes);
        if (!operation->reservation)
        {
            return reject(admission_errc::resident_limit);
        }

        const auto source = catalog.find(operation->request.asset_id);
        if (chunks && !prepare_bundle(*this, *operation, *chunks))
        {
            return reject(admission_errc::temporary_limit);
        }

        file = chunks ? !chunks->empty()
                      : source != catalog.end() &&
                            !std::holds_alternative<memory_asset>(source->second);
        if (file)
        {
            if (storage_failure)
            {
                prepared.emplace(*storage_failure);
            }
            else
            {
                operation->cancellation_wakeup.emplace(operation->options.cancellation,
                                                       io_wakeup{weak_from_this()});
                queue.push_back(chunks ? bundle_transfer(operation) : operation);
            }
        }

        bundle_pending += static_cast<std::size_t>(chunks.has_value());
        ++pending;
    }
    if (file && !prepared)
    {
        files->wake();
    }
    else
    {
        schedule(operation, std::move(prepared));
    }

    return read_admission::success(std::move(finished));
}

} // namespace atlas::streaming::detail
