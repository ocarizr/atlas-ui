/** @file @brief Sparse paint state changes invalidate descendants without changing geometry. */
#include "tree_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <cmath>

namespace atlas::ui
{
/// @brief Invalid input and component allocation failure leave existing appearance untouched.
frame_status element_tree::set_paint(element_handle target, const paint_style& style)
{
    if (const auto status = access(); !status)
    {
        return status;
    }

    if (!impl_->live(target))
    {
        return {frame_errc::invalid_request};
    }

    const impl::guard guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations, {"ui.tree.set_paint", "ui.cpu"}};
    const auto index = target.index;
    if (style.image)
    {
        if (!try_fit_image({}, *style.image, style.uv))
        {
            scope.fail();
            return {frame_errc::invalid_request};
        }
    }

    const auto valid = [](float value)
    {
        return std::isfinite(value) && value >= 0 && value <= 1;
    };
    if (!std::all_of(style.color.begin(), style.color.end(), valid) || !valid(style.uv.x) ||
        !valid(style.uv.y) || !valid(style.uv.width) || !valid(style.uv.height) ||
        style.uv.x + style.uv.width > 1 || style.uv.y + style.uv.height > 1 ||
        !std::isfinite(style.translation.x) || !std::isfinite(style.translation.y) ||
        !valid_scalar(property::scale_x, style.scale.x) ||
        !valid_scalar(property::scale_y, style.scale.y) ||
        !valid_scalar(property::rotate, style.rotation))
    {
        scope.fail();
        return {frame_errc::invalid_request};
    }

    const auto entity = impl_->slots[index].entity;
    auto& node = impl_->at(index);
    auto appearance = style;
    if (appearance.material)
    {
        if (!valid_material(*appearance.material))
        {
            scope.fail();
            return {frame_errc::invalid_request};
        }
    }

    appearance.translation = {};
    appearance.scale = {1, 1};
    appearance.rotation = 0;
    const auto* previous = impl_->registry.try_get<paint_style>(entity);
    const bool changed_appearance = (previous ? *previous : paint_style{}) != appearance;
    if (!changed_appearance && node.translation == style.translation && node.scale == style.scale &&
        node.rotation == style.rotation)
    {
        return {};
    }

    if (changed_appearance)
    {
        if (appearance == paint_style{})
        {
            impl_->registry.remove<paint_style>(entity);
        }
        else
        {
            impl_->registry.emplace_or_replace<paint_style>(entity, appearance);
        }
    }

    node.translation = style.translation;
    node.scale = style.scale;
    node.rotation = style.rotation;
    impl_->subtree(index, false);
    return {};
}

/// @brief Registry storage never escapes to callers or worker jobs.
paint_style element_tree::paint(element_handle target) const
{
    if (!access())
    {
        return {};
    }

    if (!impl_->live(target))
    {
        return {};
    }

    const auto index = target.index;
    const auto* value = impl_->registry.try_get<paint_style>(impl_->slots[index].entity);
    auto style = value ? *value : paint_style{};
    const auto& node = impl_->at(index);
    style.translation = node.translation;
    style.scale = node.scale;
    style.rotation = node.rotation;
    return style;
}

/// @brief Resolve a material value into the existing sparse paint component.
frame_status element_tree::set_material(element_handle target, const material_style& value)
{
    auto style = paint(target);
    style.material = value;
    return set_paint(target, style);
}

/// @brief Copy the material without exposing storage to animation or renderer callers.
std::optional<material_style> element_tree::material(element_handle target) const
{
    return paint(target).material;
}
} // namespace atlas::ui
