/** @file @brief Validated layout input mutation and all-or-nothing computed-state publication. */
#include "layout_validation.hpp"
#include "tree_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::ui
{
/// @brief Never wrap a snapshot revision into a previously published input identity.
bool element_tree::impl::ensure_layout_revision() const
{
    if (layout_revision == std::numeric_limits<std::uint64_t>::max())
    {
        return false;
    }

    return true;
}

/// @brief Leaf and single-child container invariants hold for creation and reparenting.
bool element_tree::impl::validate_parent(std::uint32_t parent) const
{
    if (parent == none)
    {
        return true;
    }

    const auto& value = at(parent);
    if (std::holds_alternative<leaf_layout>(value.panel) ||
        ((std::holds_alternative<size_box_layout>(value.panel) ||
          std::holds_alternative<scroll_layout>(value.panel)) &&
         value.first != none))
    {
        return false;
    }

    return true;
}

/// @brief Copying scalar style values cannot fail after the validated commit boundary.
frame_status element_tree::set_layout(element_handle target, const layout_style& style)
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
    diagnostics::operation_measurement scope{impl_->destinations, {"ui.tree.set_layout", "ui.cpu"}};
    const auto index = target.index;
    if (!detail::validate_style(style))
    {
        scope.fail();
        return {frame_errc::invalid_request};
    }

    auto& value = impl_->at(index);
    if (style == value.layout)
    {
        return {};
    }

    if (!impl_->ensure_layout_revision())
    {
        scope.fail();
        return {frame_errc::capacity_exceeded};
    }

    value.layout = style;
    impl_->subtree(index, true);
    impl_->ancestors(value.parent);
    ++impl_->layout_revision;
    return {};
}

/// @brief Return requested parameters without exposing mutable components.
layout_style element_tree::layout(element_handle target) const
{
    if (!access())
    {
        return {};
    }

    if (!impl_->live(target))
    {
        return {};
    }

    return impl_->at(target.index).layout;
}

/// @brief Viewport changes invalidate every root, including alignment-only changes.
frame_status element_tree::set_viewport(layout_rect viewport)
{
    if (const auto status = access(); !status)
    {
        return status;
    }

    const impl::guard guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations, {"ui.tree.viewport", "ui.cpu"}};
    if (!detail::validate_viewport(viewport))
    {
        scope.fail();
        return {frame_errc::invalid_request};
    }

    if (viewport == impl_->viewport)
    {
        return {};
    }

    if (!impl_->ensure_layout_revision())
    {
        scope.fail();
        return {frame_errc::capacity_exceeded};
    }

    for (std::uint32_t index = 0; index < impl_->slots.size(); ++index)
    {
        if (impl_->slots[index].entity == entt::null)
        {
            continue;
        }

        auto& node = impl_->at(index);
        node.computed_valid = false;
        node.dirty = {true, true};
    }

    impl_->viewport = viewport;
    ++impl_->layout_revision;
    return {};
}

/// @brief Validate the entire result before writing or acknowledging any computed state.
frame_status element_tree::publish_layout(const layout_snapshot& result)
{
    if (const auto status = access(); !status)
    {
        return status;
    }

    const impl::guard guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations,
                                             {"ui.tree.publish_layout", "ui.cpu"}};
    if (result.session() != impl_->session || result.revision() != impl_->layout_revision ||
        result.viewport() != impl_->viewport || result.items().size() != impl_->count)
    {
        scope.fail();
        return {frame_errc::invalid_request};
    }

    for (const auto& item : result.items())
    {
        if (!impl_->live(item.target))
        {
            scope.fail();
            return {frame_errc::invalid_request};
        }
    }

    for (const auto& item : result.items())
    {
        auto& node = impl_->at(item.target.index);
        if (!node.computed || *node.computed != item.geometry)
        {
            node.dirty.paint = true;
        }

        node.computed = item.geometry;
        node.computed_valid = true;
        node.dirty.layout = false;
    }

    return {};
}

/// @brief Acknowledging dirty flags cannot expose invalidated numeric geometry.
std::optional<layout_geometry> element_tree::computed(element_handle target) const
{
    if (!access())
    {
        return {};
    }

    if (!impl_->live(target))
    {
        return {};
    }

    const auto& node = impl_->at(target.index);
    for (auto index = target.index; index != impl::none; index = impl_->at(index).parent)
    {
        if (!impl_->at(index).computed_valid)
        {
            return std::nullopt;
        }
    }

    return node.computed;
}
} // namespace atlas::ui
