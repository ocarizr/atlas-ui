/** @file @brief Bounded normalized slots and typed panel policy validation. */
#include "canvas_validation.hpp"
#include "stack_validation.hpp"
#include <cmath>
#include <type_traits>

namespace atlas::ui::detail
{
namespace
{
/// @brief Anchors and pivots deliberately disallow extrapolation beyond the normalized domain.
bool normalized(float value)
{
    return std::isfinite(value) && value >= 0 && value <= 1;
}

/// @brief Absolute-child measurement accepts no parent-dependent axis equation.
bool validate_axis(canvas_axis value, canvas_measure measure)
{
    if (!normalized(value.anchor_min) || !normalized(value.anchor_max) ||
        value.anchor_max < value.anchor_min || !normalized(value.pivot) ||
        !std::isfinite(value.offset_min) || !std::isfinite(value.offset_max) ||
        (value.sizing != canvas_sizing::desired && value.sizing != canvas_sizing::stretch))
    {
        return false;
    }

    if (measure == canvas_measure::absolute_children &&
        (value.anchor_min != 0 || value.anchor_max != 0 || value.sizing != canvas_sizing::desired))
    {
        return false;
    }

    return true;
}
} // namespace

/// @brief Only the selected typed policy owns its configuration.
bool validate_panel(const panel_layout& panel)
{
    return std::visit(
        [](const auto& value)
        {
            using policy =
                std::decay_t<decltype(value)>; ///< Selected typed container configuration.
            if constexpr (std::is_same_v<policy, horizontal_layout> ||
                          std::is_same_v<policy, vertical_layout>)
            {
                if (!validate_stack_policy(value.distribution, value.fill, value.overflow))
                {
                    return false;
                }

                if (!std::isfinite(value.spacing) || value.spacing < 0)
                {
                    return false;
                }
            }
            else if constexpr (std::is_same_v<policy, scroll_layout>)
            {
                if (!std::isfinite(value.offset.x) || !std::isfinite(value.offset.y))
                {
                    return false;
                }
            }
            else if constexpr (std::is_same_v<policy, canvas_layout>)
            {
                if (value.measure != canvas_measure::intrinsic &&
                    value.measure != canvas_measure::absolute_children)
                {
                    return false;
                }
            }

            return true;
        },
        panel);
}

/// @brief Both axes validate before any sparse component can be changed.
bool validate_slot(const canvas_slot& slot, canvas_layout panel)
{
    return validate_axis(slot.horizontal, panel.measure) &&
           validate_axis(slot.vertical, panel.measure);
}

/// @brief A visual origin is independent from layout placement pivots.
bool validate_visual(visual_style visual)
{
    if (!normalized(visual.origin.x) || !normalized(visual.origin.y))
    {
        return false;
    }

    return true;
}
} // namespace atlas::ui::detail
