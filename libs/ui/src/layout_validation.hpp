/** @file @brief Shared validation of trusted layout parameters and numeric output. */
#pragma once
#include <atlas/ui/layout_types.hpp>

namespace atlas::ui::detail
{
bool validate_style(
    const layout_style& value);            ///< Reject invalid enums, extents, insets and bounds.
bool validate_viewport(layout_rect value); ///< Reject negative extents and unrepresentable edges.
} // namespace atlas::ui::detail
