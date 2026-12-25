/**
 * @file
 * @brief Shared half-open vertical window admission over immutable exact source geometry.
 */
#pragma once
#include <atlas/ui/phase_results.hpp>
#include <atlas/ui/virtual_source.hpp>

namespace atlas::ui
{
/// @brief Logical indices only; realizing the admitted rows remains an owner responsibility.
struct virtual_range
{
    std::size_t first = 0; ///< Inclusive logical index.
    std::size_t last = 0;  ///< Exclusive logical index.

    frame_status status{}; ///< Separate a valid empty range from rejected geometry or policy.

    std::size_t size() const noexcept
    {
        return last - first;
    } ///< Admitted row count.
};

/// @brief Reject overflow rather than truncating visible rows or requested overscan.
virtual_range visible_vertical_range(const item_source& source, float offset, float height,
                                     std::size_t overscan, std::size_t max_realized);
} // namespace atlas::ui
