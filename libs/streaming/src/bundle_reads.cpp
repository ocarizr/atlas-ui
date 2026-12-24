/** @file @brief Ready-job verification and exact assembly of bundle chunks. */
#include "streamer_state.hpp"
#include <algorithm>
#include <array>
#include <atlas/diagnostics/instrumentation.hpp>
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

/// @brief Reject a malformed or damaged chunk with bounded route context.
void require_chunk(bool condition, const read_operation& read, const bundle_chunk& chunk)
{
    if (!condition)
    {
        throw std::invalid_argument("Bundle chunk integrity or encoding failure for asset " +
                                    read.request.asset_id + ", member " +
                                    std::to_string(chunk.member) + ", logical offset " +
                                    std::to_string(chunk.logical_offset));
    }
}

/// @brief Validate canonical Base64 while writing only the selected decoded interval.
void decode_base64(const read_operation& read, const bundle_chunk& chunk,
                   std::span<const std::uint8_t> stored, std::size_t decoded_size,
                   std::size_t first, std::span<std::uint8_t> output)
{
    const auto padding = (3 - decoded_size % 3) % 3;
    const auto encoded_digits = stored.size() - padding;
    unsigned bits = 0;
    unsigned pending = 0;
    std::size_t position = 0;
    for (auto value : stored.first(encoded_digits))
    {
        const auto digit = digits[value];
        require_chunk(digit != invalid_digit, read, chunk);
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

    require_chunk(position == decoded_size && (bits & ((1U << pending) - 1)) == 0 &&
                      std::ranges::all_of(stored.last(padding),
                                          [](auto byte)
                                          {
                                              return byte == '=';
                                          }),
                  read, chunk);
}

/// @brief Decode exactly one current, self-contained frame into the reserved logical extent.
void decode_zstd(read_operation& read, const bundle_chunk& chunk,
                 std::span<const std::uint8_t> frame, std::span<std::uint8_t> decoded,
                 std::size_t first, std::span<std::uint8_t> output)
{

    constexpr std::array<std::uint8_t, 4> magic{0x28, 0xb5, 0x2f, 0xfd};
    require_chunk(std::ranges::equal(frame.first(magic.size()), magic) &&
                      ZSTD_getFrameContentSize(frame.data(), frame.size()) == decoded.size() &&
                      ZSTD_getDictID_fromFrame(frame.data(), frame.size()) == 0 &&
                      ZSTD_findFrameCompressedSize(frame.data(), frame.size()) == frame.size(),
                  read, chunk);

    // The pinned one-shot decoder uses a fixed-size context and the destination as its history.
    const std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> context{ZSTD_createDCtx(),
                                                                       &ZSTD_freeDCtx};
    if (!context)
    {
        read.failure_code = read_errc::out_of_memory;
        throw std::bad_alloc{};
    }

    require_chunk(ZSTD_sizeof_DCtx(context.get()) <= zstd_context_budget &&
                      ZSTD_decompressDCtx(context.get(), decoded.data(), decoded.size(),
                                          frame.data(), frame.size()) == decoded.size(),
                  read, chunk);
    std::ranges::copy(decoded.subspan(first, output.size()), output.begin());
}

/// @brief Verify the entire stored chunk and copy just its intersection with the logical read.
void copy_chunk(read_operation& read, std::span<const std::uint8_t> transfer,
                const diagnostics::services& destinations)
{
    auto& plan = *read.bundle;
    const auto& chunk = plan.remaining.front();
    require_chunk(transfer.size() == chunk.padding + chunk.stored_size, read, chunk);
    const auto stored = transfer.subspan(chunk.padding);
    const auto gap = transfer.first(chunk.padding);
    require_chunk(std::ranges::all_of(gap,
                                      [](auto byte)
                                      {
                                          return byte == 0;
                                      }) &&
                      bundle_check(stored) == chunk.check,
                  read, chunk);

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
        read.failure_code = read_errc::invalid_data;
        auto transformed = std::span(*scratch).first(extent);
        decode_base64(read, chunk, stored, extent, 0, transformed);
        auto bytes = transformed.first(size);
        if (chunk.cipher)
        {
            asset_crypto::tag proof{};
            std::ranges::copy(std::as_bytes(transformed.last(proof.size())), proof.begin());
            const auto opened =
                chunk.cipher->open(chunk.counter, {}, std::as_writable_bytes(bytes), proof);
            require_chunk(opened.has_value(), read, chunk);
        }

        if (chunk.frame_size)
        {
            const diagnostics::operation_scope scope{destinations,
                                                     {"bundle.decompress", "streaming.cpu"}};
            decode_zstd(read, chunk, bytes, std::span(*scratch).subspan(extent), skip, output);
        }
        else
        {
            std::ranges::copy(bytes.subspan(skip, output.size()), output.begin());
        }
    }
    else
    {
        decode_base64(read, chunk, stored, chunk.logical_size, skip, output);
    }

    plan.remaining = plan.remaining.subspan(1);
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

    acquisition terminal;
    try
    {
        if (parent->options.cancellation.stop_requested())
        {
            throw jobs::job_cancelled{};
        }

        if (result && std::holds_alternative<std::exception_ptr>(*result))
        {
            parent->failure_code = operation->failure_code;
            std::rethrow_exception(std::get<std::exception_ptr>(*result));
        }

        if (!plan.output)
        {
            parent->failure_code = read_errc::out_of_memory;
            plan.output = allocate_buffer(parent->reservation);
        }

        if (result)
        {
            parent->failure_code = read_errc::invalid_data;
            copy_chunk(*parent, *std::get<std::shared_ptr<const asset_bytes>>(*result),
                       destinations);
            result.reset();
            if (parent->options.cancellation.stop_requested())
            {
                throw jobs::job_cancelled{};
            }
        }

        if (!plan.remaining.empty())
        {
            const std::lock_guard lock{mutex};
            if (storage_failure)
            {
                parent->failure_code = read_errc::io_error;
                std::rethrow_exception(storage_failure);
            }

            parent->failure_code = read_errc::out_of_memory;
            queue.push_back(bundle_transfer(parent));
            files->wake();
            return;
        }

        terminal = std::shared_ptr<const asset_bytes>{std::move(plan.output)};
    }
    catch (...)
    {
        terminal = std::current_exception();
    }

    result.reset();
    plan.output.reset();
    plan.temporary.reset();
    deliver(parent, std::move(terminal));
}
} // namespace atlas::streaming::detail
