/** @file @brief Ready-job verification and exact assembly of plain bundle chunks. */
#include "streamer_state.hpp"
#include <algorithm>
#include <array>
#include <limits>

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

/// @brief Verify the entire stored chunk and decode directly into the requested intersection.
void copy_chunk(read_operation& read, std::span<const std::uint8_t> transfer)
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
    const auto padding = (3 - chunk.logical_size % 3) % 3;
    const auto encoded_digits = stored.size() - padding;
    unsigned bits = 0;
    unsigned pending = 0;
    auto position = chunk.logical_offset;
    for (auto value : stored.first(encoded_digits))
    {
        const auto digit = digits[value];
        require_chunk(digit != invalid_digit, read, chunk);
        bits = (bits << 6) | digit;
        pending += 6;
        if (pending >= 8)
        {
            pending -= 8;
            if (position >= first && position < last)
            {
                (*plan.output)[position - read.request.offset] =
                    static_cast<std::uint8_t>(bits >> pending);
            }

            ++position;
        }
    }

    require_chunk(position == chunk.logical_offset + chunk.logical_size &&
                      (bits & ((1U << pending) - 1)) == 0 &&
                      std::ranges::all_of(stored.last(padding),
                                          [](auto byte)
                                          {
                                              return byte == '=';
                                          }),
                  read, chunk);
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
                                     std::optional<read_result> result)
{
    const auto& parent = operation->bundle_owner ? operation->bundle_owner : operation;
    auto& plan = *parent->bundle;
    if (operation->bundle_owner)
    {
        operation->reservation.reset();
    }

    read_result terminal;
    try
    {
        if (parent->options.cancellation.stop_requested())
        {
            throw jobs::job_cancelled{};
        }

        if (result && std::holds_alternative<std::exception_ptr>(*result))
        {
            std::rethrow_exception(std::get<std::exception_ptr>(*result));
        }

        if (!plan.output)
        {
            plan.output = allocate_buffer(parent->reservation);
        }

        if (result)
        {
            copy_chunk(*parent, *std::get<std::shared_ptr<const asset_bytes>>(*result));
            result.reset();
        }

        if (!plan.remaining.empty())
        {
            const std::lock_guard lock{mutex};
            if (storage_failure)
            {
                std::rethrow_exception(storage_failure);
            }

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
