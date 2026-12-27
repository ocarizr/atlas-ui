/** @file @brief Deterministic finite geometry guards without native/platform dependencies. */
#include "layout_validation.hpp"
#include <cmath>

namespace atlas::ui::detail
{
namespace
{
/// @brief Lower bounds and content hints never use infinity or negative dimensions.
bool nonnegative(float value)
{
    return std::isfinite(value) && value >= 0;
}

/// @brief Maxima alone can express an unbounded axis.
bool bound(float minimum, float maximum)
{
    return nonnegative(minimum) && !std::isnan(maximum) && maximum >= minimum;
}

/// @brief Insets have no hidden negative-margin or overflow compensation behavior.
bool insets(layout_insets value)
{
    return nonnegative(value.left) && nonnegative(value.top) && nonnegative(value.right) &&
           nonnegative(value.bottom);
}

/// @brief Unknown enum values cannot silently become a different alignment mode.
bool alignment(layout_alignment value)
{
    return value == layout_alignment::stretch || value == layout_alignment::start ||
           value == layout_alignment::center || value == layout_alignment::end;
}
} // namespace

/// @brief Validation precedes live state mutation.
bool validate_style(const layout_style& value)
{
    if (!nonnegative(value.intrinsic.width) || !nonnegative(value.intrinsic.height) ||
        !insets(value.padding) || !insets(value.margin) ||
        !bound(value.constraints.minimum.width, value.constraints.maximum.width) ||
        !bound(value.constraints.minimum.height, value.constraints.maximum.height) ||
        !alignment(value.horizontal) || !alignment(value.vertical))
    {
        return false;
    }

    return true;
}

/// @brief The root's right/bottom coordinates must be representable too.
bool validate_viewport(layout_rect value)
{
    if (!std::isfinite(value.x) || !std::isfinite(value.y) || !nonnegative(value.width) ||
        !nonnegative(value.height) ||
        std::abs(static_cast<double>(value.x) + value.width) > std::numeric_limits<float>::max() ||
        std::abs(static_cast<double>(value.y) + value.height) > std::numeric_limits<float>::max())
    {
        return false;
    }

    return true;
}
} // namespace atlas::ui::detail
