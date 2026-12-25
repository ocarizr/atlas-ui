/** @file @brief Atomic policy changes validate arity and existing child slots before mutation. */
#include "canvas_validation.hpp"
#include "grid_validation.hpp"
#include "stack_validation.hpp"
#include "tree_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::ui
{
/// @brief Sparse override lookup never allocates a default canvas slot.
canvas_slot element_tree::impl::child_slot(std::uint32_t index) const
{
    const auto* slot = registry.try_get<canvas_slot>(slots[index].entity);
    return slot ? *slot : canvas_slot{};
}

/// @brief Check existing children before changing a parent's panel domain.
bool element_tree::impl::compatible_panel(std::uint32_t index, const panel_layout& panel) const
{
    if (!detail::validate_panel(panel))
    {
        return false;
    }

    if (!validate_boundary_panel(index, panel))
    {
        return false;
    }

    const auto& target_node = at(index);
    if ((std::holds_alternative<leaf_layout>(panel) && target_node.first != impl::none) ||
        ((std::holds_alternative<size_box_layout>(panel) ||
          std::holds_alternative<scroll_layout>(panel)) &&
         target_node.first != impl::none && at(target_node.first).next != impl::none))
    {
        return false;
    }

    if (const auto* canvas = std::get_if<canvas_layout>(&panel))
    {
        for (auto child = target_node.first; child != impl::none; child = at(child).next)
        {
            if (!detail::validate_slot(child_slot(child), *canvas))
            {
                return false;
            }
        }
    }

    if (const auto* grid = std::get_if<grid_layout>(&panel))
    {
        if (!grid->valid())
        {
            return false;
        }

        for (auto child = target_node.first; child != impl::none; child = at(child).next)
        {
            const auto* slot = registry.try_get<grid_slot>(slots[child].entity);
            if (!validate_grid_slot(slot ? *slot : grid_slot{}, *grid))
            {
                return false;
            }
        }
    }

    return true;
}

/// @brief Every conversion is checked before clearing incompatible parent-owned metadata.
frame_status element_tree::set_panel(element_handle target, const panel_layout& panel)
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
    diagnostics::operation_measurement scope{impl_->destinations, {"ui.tree.set_panel", "ui.cpu"}};
    const auto index = target.index;
    if (!impl_->compatible_panel(index, panel))
    {
        scope.fail();
        return {frame_errc::invalid_request};
    }

    auto& node = impl_->at(index);
    if (node.panel == panel)
    {
        return {};
    }

    if (!impl_->ensure_layout_revision())
    {
        scope.fail();
        return {frame_errc::capacity_exceeded};
    }

    node.panel = panel;
    if (!std::holds_alternative<canvas_layout>(panel))
    {
        for (auto child = node.first; child != impl::none; child = impl_->at(child).next)
        {
            impl_->registry.remove<canvas_slot>(impl_->slots[child].entity);
        }
    }

    if (!detail::stack_panel(panel))
    {
        for (auto child = node.first; child != impl::none; child = impl_->at(child).next)
        {
            impl_->registry.remove<stack_slot>(impl_->slots[child].entity);
        }
    }

    if (!std::holds_alternative<grid_layout>(panel))
    {
        for (auto child = node.first; child != impl::none; child = impl_->at(child).next)
        {
            impl_->registry.remove<grid_slot>(impl_->slots[child].entity);
        }
    }

    impl_->subtree(index, true);
    impl_->ancestors(node.parent);
    ++impl_->layout_revision;
    return {};
}

/// @brief Copying a small policy never exposes registry references.
panel_layout element_tree::panel(element_handle target) const
{
    if (!access())
    {
        return {};
    }

    if (!impl_->live(target))
    {
        return {};
    }

    return impl_->at(target.index).panel;
}

/// @brief Reject inaccessible or stale targets without exposing default state as live data.
std::optional<panel_layout> element_tree::try_panel(element_handle target) const
{
    if (!contains(target))
    {
        return std::nullopt;
    }

    return panel(target);
}
} // namespace atlas::ui
