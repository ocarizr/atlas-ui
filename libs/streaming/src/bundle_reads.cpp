/** @file @brief Ready-job verification and exact assembly of bundle chunks. */
#include "streamer_state.hpp"
#include <algorithm>
#include <array>
#include <atlas/diagnostics/services.hpp>
#include <zstd.h>

namespace atlas::streaming::detail
{
namespace
{
constexpr std::string_view alphabet =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; ///< Plain 1.0 encoding.
constexpr std::uint8_t invalid_digit = 255; ///< Outside the six-bit alphabet.
constexpr auto digits = []
{
    std::array<std::uint8_t, 256> result{};
    result.fill(invalid_digit);
    for (std::size_t index = 0; index < alphabet.size(); ++index)
    {
        result[static_cast<unsigned char>(alphabet[index])] = static_cast<std::uint8_t>(index);
    }

    return result;
}(); ///< Lookup table for strict padded Base64.

/// @brief Validate canonical Base64 while writing only the selected decoded interval.
bool decode_base64(std::span<const std::uint8_t> stored, std::size_t decoded_size,
                   std::size_t first, std::span<std::uint8_t> output)
{
    const auto padding = (3 - decoded_size % 3) % 3;
    if (padding > stored.size())
    {
        return false;
    }

    const auto encoded_digits = stored.size() - padding;
    unsigned bits = 0;
    unsigned pending = 0;
    std::size_t position = 0;
    for (auto value : stored.first(encoded_digits))
    {
        const auto digit = digits[value];
        if (!(digit != invalid_digit))
        {
            return false;
        }

        bits = (bits << 6) | digit;
        pending += 6;
        if (pending >= 8)
        {
            pending -= 8;
            if (position >= first && position - first < output.size())
            {
                output[position - first] = static_cast<std::uint8_t>(bits >> pending);
            }

            ++position;
        }
    }

    if (!(position == decoded_size && (bits & ((1U << pending) - 1)) == 0 &&
          std::ranges::all_of(stored.last(padding),
                              [](auto byte)
                              {
                                  return byte == '=';
                              })))
    {
        return false;
    }

    return true;
}

/// @brief Decode exactly one current, self-contained frame into the reserved logical extent.
bool decode_zstd(read_operation& read, std::span<const std::uint8_t> frame,
                 std::span<std::uint8_t> decoded, std::size_t first, std::span<std::uint8_t> output)
{

    constexpr std::array<std::uint8_t, 4> magic{0x28, 0xb5, 0x2f, 0xfd};
    if (!(frame.size() >= magic.size() && std::ranges::equal(frame.first(magic.size()), magic) &&
          ZSTD_getFrameContentSize(frame.data(), frame.size()) == decoded.size() &&
          ZSTD_getDictID_fromFrame(frame.data(), frame.size()) == 0 &&
          ZSTD_findFrameCompressedSize(frame.data(), frame.size()) == frame.size()))
    {
        return false;
    }

    // The pinned one-shot decoder uses a fixed-size context and the destination as its history.
    const std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> context{ZSTD_createDCtx(),
                                                                       &ZSTD_freeDCtx};
    if (!context)
    {
        read.failure_code = read_errc::out_of_memory;
        return false;
    }

    if (!(ZSTD_sizeof_DCtx(context.get()) <= zstd_context_budget &&
          ZSTD_decompressDCtx(context.get(), decoded.data(), decoded.size(), frame.data(),
                              frame.size()) == decoded.size()))
    {
        return false;
    }

    std::ranges::copy(decoded.subspan(first, output.size()), output.begin());
    return true;
}

/// @brief Verify the entire stored chunk and copy just its intersection with the logical read.
bool copy_chunk(read_operation& read, std::span<const std::uint8_t> transfer,
                const diagnostics::services& destinations)
{
    auto& plan = *read.bundle;
    const auto& chunk = plan.remaining.front();
    if (!(transfer.size() == chunk.padding + chunk.stored_size))
    {
        return false;
    }

    const auto stored = transfer.subspan(chunk.padding);
    const auto gap = transfer.first(chunk.padding);
    if (!(std::ranges::all_of(gap,
                              [](auto byte)
                              {
                                  return byte == 0;
                              }) &&
          bundle_check(stored) == chunk.check))
    {
        return false;
    }

    const auto first = std::max(chunk.logical_offset, read.request.offset);
    const auto last = std::min(chunk.logical_offset + chunk.logical_size,
                               read.request.offset + read.request.size);
    auto output = std::span(*plan.output).subspan(first - read.request.offset, last - first);
    const auto skip = first - chunk.logical_offset;
    if (chunk.cipher || chunk.frame_size)
    {
        const auto size = chunk.frame_size ? chunk.frame_size : chunk.logical_size;
        const auto extent = size + (chunk.cipher ? asset_crypto::tag_bytes : 0);
        const auto decoded_size = chunk.frame_size ? chunk.logical_size : 0;
        read.failure_code = read_errc::out_of_memory;
        auto scratch = allocate_buffer(plan.temporary, extent + decoded_size);
        if (!scratch)
        {
            return false;
        }

        read.failure_code = read_errc::invalid_data;
        auto transformed = std::span(*scratch).first(extent);
        if (!decode_base64(stored, extent, 0, transformed))
        {
            return false;
        }

        auto bytes = transformed.first(size);
        if (chunk.cipher)
        {
            asset_crypto::tag proof{};
            std::ranges::copy(std::as_bytes(transformed.last(proof.size())), proof.begin());
            const auto opened =
                chunk.cipher->open(chunk.counter, {}, std::as_writable_bytes(bytes), proof);
            if (!(opened.has_value()))
            {
                return false;
            }
        }

        if (chunk.frame_size)
        {
            diagnostics::operation_measurement scope{destinations,
                                                     {"bundle.decompress", "streaming.cpu"}};
            if (!decode_zstd(read, bytes, std::span(*scratch).subspan(extent), skip, output))
            {
                scope.fail();
                return false;
            }
        }
        else
        {
            std::ranges::copy(bytes.subspan(skip, output.size()), output.begin());
        }
    }
    else
    {
        if (!decode_base64(stored, chunk.logical_size, skip, output))
        {
            return false;
        }
    }

    plan.remaining = plan.remaining.subspan(1);
    return true;
}
} // namespace

/// @brief Borrow the logical parent's single-chunk reservation for one native operation.
std::shared_ptr<read_operation> bundle_transfer(const std::shared_ptr<read_operation>& parent)
{
    const auto& plan = *parent->bundle;
    const auto& chunk = plan.remaining.front();
    auto transfer = std::make_shared<read_operation>();
    transfer->request = {member_name(chunk.member), chunk.stored_offset - chunk.padding,
                         chunk.stored_size + chunk.padding};
    transfer->options = parent->options;
    transfer->reservation = plan.temporary;
    transfer->bundle_owner = parent;
    return transfer;
}

/// @brief Continue only from a completed transfer; never wait for storage on the job pool.
void streamer_state::continue_bundle(const std::shared_ptr<read_operation>& operation,
                                     std::optional<acquisition> result)
{
    const auto& parent = operation->bundle_owner ? operation->bundle_owner : operation;
    auto& plan = *parent->bundle;
    if (operation->bundle_owner)
    {
        operation->reservation.reset();
    }

    const auto retire_failed = [&](read_failure error)
    {
        result.reset();
        plan.output.reset();
        plan.temporary.reset();
        deliver(parent, error);
    };
    if (result && std::holds_alternative<read_failure>(*result))
    {
        retire_failed(std::get<read_failure>(*result));
        return;
    }

    if (parent->options.cancellation.stop_requested())
    {
        retire_failed({read_errc::cancelled});
        return;
    }

    acquisition terminal;
    if (!plan.output)
    {
        parent->failure_code = read_errc::out_of_memory;
        plan.output = allocate_buffer(parent->reservation);
        if (!plan.output)
        {
            retire_failed({parent->failure_code});
            return;
        }
    }

    if (result)
    {
        parent->failure_code = read_errc::invalid_data;
        if (!copy_chunk(*parent, *std::get<std::shared_ptr<const asset_bytes>>(*result),
                        destinations))
        {
            retire_failed({parent->failure_code});
            return;
        }

        result.reset();
        if (parent->options.cancellation.stop_requested())
        {
            retire_failed({read_errc::cancelled});
            return;
        }
    }

    if (!plan.remaining.empty())
    {
        const std::lock_guard lock{mutex};
        if (!storage_failure)
        {
            parent->failure_code = read_errc::out_of_memory;
            queue.push_back(bundle_transfer(parent));
            files->wake();
            return;
        }

        terminal = *storage_failure;
    }
    else
    {
        terminal = std::shared_ptr<const asset_bytes>{std::move(plan.output)};
    }

    result.reset();
    plan.output.reset();
    plan.temporary.reset();
    deliver(parent, std::move(terminal));
}
} // namespace atlas::streaming::detail
