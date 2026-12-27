/** @file
 * @brief Size/load-aware memory copies with explicit child ownership and no worker waits.
 */
#include "asset_reader.hpp"
#include "streamer_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <stdexcept>

namespace atlas::streaming::detail
{
namespace
{
/// @brief Shared copy ownership and an outstanding-work counter including the submitting parent.
struct memory_copy
{
    /// @brief Shared completion/admission state.
    std::shared_ptr<streamer_state> state;
    /// @brief Accepted read and caller cancellation signal.
    std::shared_ptr<read_operation> operation;
    /// @brief Immutable source pinned until all copy bodies finish.
    std::shared_ptr<const asset_bytes> source;
    /// @brief Distinct aligned output retained until publication.
    std::shared_ptr<asset_bytes> output;
    /// @brief Parent submission claim plus admitted copy bodies.
    std::atomic<std::size_t> remaining{1};
    /// @brief First failure survives until all published children finish.
    std::mutex mutex; ///< Serialize competing errors.
    /// @brief Preserve the first failure until every outstanding copy is retired.
    std::optional<read_errc> failure;

    /// @brief Record an error without overwriting an earlier cause.
    void fail(read_errc code) noexcept
    {
        const std::lock_guard lock{mutex};
        if (!failure)
        {
            failure = code;
        }
    }

    /// @brief Last body/submission claim publishes complete bytes or the original failure exactly
    /// once.
    void finish()
    {
        if (remaining.fetch_sub(1) != 1)
        {
            return;
        }

        if (const auto error = failure)
        {
            output.reset();
            state->deliver(operation, read_failure{*error});
        }
        else
        {
            state->deliver(operation, std::shared_ptr<const asset_bytes>{std::move(output)});
        }
    }
};

/// @brief One disjoint byte range plus retained copy ownership.
struct copy_chunk
{
    /// @brief Immutable input, owned output and completion counter.
    std::shared_ptr<memory_copy> copy;
    /// @brief Output-relative chunk start; source adds the requested asset offset.
    std::size_t offset;
    /// @brief Exact chunk length, bounded by both source and output.
    std::size_t size;
};

/// @brief Copy disjoint declared regions and always release the chunk's completion claim.
void copy_bytes(jobs::job_context& context, copy_chunk& chunk)
{
    /// @brief Release one completion claim even when access or cancellation prevents a copy.
    struct completion
    {
        memory_copy& work;     ///< Parent retains one claim during submission.
        bool reported = false; ///< Unfinished access must never publish partially copied bytes.

        ~completion()
        {
            if (!reported)
            {
                work.fail(read_errc::internal_error);
            }

            work.finish();
        } ///< Release this chunk even if legacy access tracking fails.
    } claim{*chunk.copy};

    diagnostics::operation_measurement scope{chunk.copy->state->destinations,
                                             {"read.copy_chunk", "streaming.cpu"}};
    if (chunk.copy->operation->options.cancellation.stop_requested())
    {
        chunk.copy->fail(read_errc::cancelled);
        scope.fail();
    }
    else
    {
        const auto input = std::span<const std::uint8_t>{*chunk.copy->source}.subspan(
            static_cast<std::size_t>(chunk.copy->operation->request.offset) + chunk.offset,
            chunk.size);
        const auto output =
            std::span<std::uint8_t>{*chunk.copy->output}.subspan(chunk.offset, chunk.size);
        auto access = context.try_access({jobs::read_access(input), jobs::write_access(output)});
        if (access.has_value())
        {
            std::copy(input.begin(), input.end(), output.begin());
        }
        else
        {
            scope.fail();
            chunk.copy->fail(read_errc::internal_error);
        }
    }

    claim.reported = true;
}
} // namespace

/// @brief Use one copy for small/busy/single-worker cases and bounded children for substantial
/// ready work.
void streamer_state::read_memory(jobs::job_context& context,
                                 const std::shared_ptr<read_operation>& operation)
{
    if (operation->options.cancellation.stop_requested())
    {
        deliver(operation, read_failure{read_errc::cancelled});
        return;
    }

    const auto found = catalog.find(operation->request.asset_id);
    if (found == catalog.end())
    {
        deliver(operation, read_failure{read_errc::not_found});
        return;
    }

    const auto& source = std::get<memory_asset>(found->second).bytes;
    if (!source)
    {
        deliver(operation, read_failure{read_errc::invalid_data});
        return;
    }

    if (!valid_range(source->size(), operation->request))
    {
        deliver(operation, read_failure{read_errc::out_of_range});
        return;
    }

    operation->failure_code = read_errc::out_of_memory;
    auto copy = std::make_shared<memory_copy>();
    copy->state = shared_from_this();
    copy->operation = operation;
    copy->source = source;
    copy->output = allocate_buffer(operation->reservation);
    if (!copy->output)
    {
        deliver(operation, read_failure{read_errc::out_of_memory});
        return;
    }

    const auto load = jobs.statistics();
    if (!load.workers)
    {
        copy->fail(read_errc::capacity_exceeded);
        copy->finish();
        return;
    }

    const auto size = operation->request.size;
    const auto target = size / load.workers + static_cast<std::size_t>(size % load.workers != 0);
    const auto aligned_target = (target + 63) / 64 * 64;
    const auto grain = std::max(limits.copy_grain_bytes, aligned_target);
    const bool parallel = limits.parallel_copy_threshold != 0 &&
                          size >= limits.parallel_copy_threshold && size > grain &&
                          load.workers > 1 && load.queued == 0 && load.running == 1;
    if (!parallel)
    {
        ++serial_copies;
        copy_chunk chunk{copy, 0, size};
        ++copy->remaining;
        copy_bytes(context, chunk);
    }
    else
    {
        ++parallel_copies;
        for (std::size_t offset = 0; offset < size;)
        {
            const auto count = std::min(grain, size - offset);
            ++copy->remaining;
            const auto child = context.try_spawn(jobs::job_label{"stream.copy", "streaming"},
                                                 copy_chunk{copy, offset, count}, &copy_bytes);
            if (!child.admission().has_value())
            {
                copy->fail(read_errc::capacity_exceeded);
                copy->finish();
                break;
            }

            offset += count;
        }
    }

    copy->finish();
}
} // namespace atlas::streaming::detail
