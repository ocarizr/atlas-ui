/** @file @brief General paint-only origins with checked pure resolution into layout coordinates. */
#include "canvas_validation.hpp"
#include "layout_numeric.hpp"
#include "layout_validation.hpp"
#include "tree_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::ui
{
/// @brief No default component is required for elements that use the centered visual origin.
visual_style element_tree::impl::child_visual(std::uint32_t index) const
{
    const auto* value = registry.try_get<visual_style>(slots[index].entity);
    return value ? *value : visual_style{};
}

/// @brief Origin changes affect painting, never untransformed desired size or layout revision.
frame_status element_tree::set_visual(element_handle target, visual_style visual)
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
    diagnostics::operation_measurement scope{impl_->destinations, {"ui.tree.set_visual", "ui.cpu"}};
    const auto index = target.index;
    if (!detail::validate_visual(visual))
    {
        scope.fail();
        return {frame_errc::invalid_request};
    }

    if (impl_->child_visual(index) == visual)
    {
        return {};
    }

    if (visual == visual_style{})
    {
        impl_->registry.remove<visual_style>(impl_->slots[index].entity);
    }
    else
    {
        impl_->registry.emplace_or_replace<visual_style>(impl_->slots[index].entity, visual);
    }

    impl_->subtree(index, false);
    return {};
}

/// @brief Metadata can be consumed by future paint/input without borrowing mutable components.
visual_style element_tree::visual(element_handle target) const
{
    if (!access())
    {
        return {};
    }

    if (!impl_->live(target))
    {
        return {};
    }

    return impl_->child_visual(target.index);
}

/// @brief This resolves metadata only; it applies no rotation, scale or layout-bound change.
std::optional<layout_point> try_resolve_transform_origin(layout_rect bounds, visual_style visual)
{
    if (!detail::validate_viewport(bounds) || !detail::validate_visual(visual))
    {
        return std::nullopt;
    }

    detail::geometry_check check;
    const auto point =
        layout_point{check.narrow(static_cast<double>(bounds.x) +
                                  bounds.width * static_cast<double>(visual.origin.x)),
                     check.narrow(static_cast<double>(bounds.y) +
                                  bounds.height * static_cast<double>(visual.origin.y))};
    if (!check.status())
    {
        return std::nullopt;
    }

    return point;
}

/// @brief A prevalidated border has a representable transform origin.
layout_point resolve_transform_origin(layout_rect bounds, visual_style visual)
{
    return try_resolve_transform_origin(bounds, visual).value_or(layout_point{});
}
} // namespace atlas::ui
