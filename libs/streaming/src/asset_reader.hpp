/**
 * @file
 * @brief Exact-range source validation and immutable byte acquisition.
 */

#pragma once

#include "buffer_memory.hpp"
#include <atlas/streaming/asset_streamer.hpp>

namespace atlas::streaming::detail
{
using acquisition = read_result; ///< Backends return immutable bytes or a bounded failure.

/// @brief Reject overflowing or out-of-source exact ranges before allocating payload storage.
[[nodiscard]] bool valid_range(std::uint64_t length, const read_request& request) noexcept;
/// @brief Acquire one exact file range on the dedicated I/O path through the selected platform
/// adapter.
acquisition read_file_asset(const loose_file_asset& source, const read_request& request,
                            const std::shared_ptr<buffer_reservation>& reservation,
                            read_errc& code) noexcept;
} // namespace atlas::streaming::detail
