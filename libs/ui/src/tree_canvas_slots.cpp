/** @file @brief Sparse overrides exist only on children whose current parent is a canvas. */
#include "boundary_validation.hpp"
#include "canvas_validation.hpp"
#include "tree_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::ui
{
/// @brief Fail before mutation for roots, noncanvas parents or invalid slot policies.
frame_status element_tree::set_canvas_slot(element_handle target, const canvas_slot& slot)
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
    diagnostics::operation_measurement scope{impl_->destinations,
                                             {"ui.tree.set_canvas_slot", "ui.cpu"}};
    const auto index = target.index;
    const auto parent = impl_->at(index).parent;
    const auto* canvas =
        parent == impl::none ? nullptr : std::get_if<canvas_layout>(&impl_->at(parent).panel);
    if (!canvas)
    {
        scope.fail();
        return {frame_errc::invalid_request};
    }

    if (!detail::validate_slot(slot, *canvas))
    {
        scope.fail();
        return {frame_errc::invalid_request};
    }

    if (!detail::validate_boundary_values(impl_->child_boundaries(index), slot))
    {
        scope.fail();
        return {frame_errc::invalid_request};
    }

    if (impl_->child_slot(index) == slot)
    {
        return {};
    }

    if (!impl_->ensure_layout_revision())
    {
        scope.fail();
        return {frame_errc::capacity_exceeded};
    }

    if (slot == canvas_slot{})
    {
        impl_->registry.remove<canvas_slot>(impl_->slots[index].entity);
    }
    else
    {
        impl_->registry.emplace_or_replace<canvas_slot>(impl_->slots[index].entity, slot);
    }

    impl_->subtree(index, true);
    impl_->ancestors(parent);
    ++impl_->layout_revision;
    return {};
}

/// @brief Reset is an ordinary validated default-slot assignment, retaining strong failure
/// behavior.
frame_status element_tree::reset_canvas_slot(element_handle target)
{
    return set_canvas_slot(target, {});
}

/// @brief Default canvas placement is synthesized instead of stored on every child.
std::optional<canvas_slot> element_tree::canvas_slot_for(element_handle target) const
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
    const auto parent = impl_->at(index).parent;
    return parent != impl::none && std::holds_alternative<canvas_layout>(impl_->at(parent).panel)
               ? std::optional{impl_->child_slot(index)}
               : std::nullopt;
}
} // namespace atlas::ui
