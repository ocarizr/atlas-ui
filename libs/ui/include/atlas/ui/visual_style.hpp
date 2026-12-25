/**
 * @file
 * @brief General transform-origin metadata, independent from canvas placement pivots.
 */
#pragma once
#include <atlas/ui/layout_types.hpp>
#include <optional>

namespace atlas::ui
{
struct visual_style
{
    layout_point origin{0.5f, 0.5f}; ///< Normalized border-relative origin in [0, 1] on each axis.
    bool operator==(const visual_style&) const = default; ///< Exact visual equality.
}; ///< Metadata for any element; no rotation or scale is applied by layout.

[[nodiscard]] std::optional<layout_point>
try_resolve_transform_origin(layout_rect bounds,
                             visual_style visual = {}); ///< Empty for invalid geometry or metadata.
layout_point
resolve_transform_origin(layout_rect bounds,
                         visual_style visual = {}); ///< Resolve an untransformed border pivot.
} // namespace atlas::ui
