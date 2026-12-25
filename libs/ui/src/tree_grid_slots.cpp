/** @file @brief Sparse grid placement lifetime and checked owner-thread edits. */
#include "grid_validation.hpp"
#include "tree_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::ui
{
/// @brief Reject invalid parent/span before publishing metadata or advancing revisions.
frame_status element_tree::set_grid_slot(element_handle target, const grid_slot& slot)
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
                                             {"ui.tree.set_grid_slot", "ui.cpu"}};
    const auto index = target.index;
    const auto parent = impl_->at(index).parent;
    const auto* grid =
        parent != impl::none ? std::get_if<grid_layout>(&impl_->at(parent).panel) : nullptr;
    if (!grid || !validate_grid_slot(slot, *grid))
    {
        scope.fail();
        return {frame_errc::invalid_request};
    }

    const auto* current = impl_->registry.try_get<grid_slot>(impl_->slots[index].entity);
    if ((current ? *current : grid_slot{}) == slot)
    {
        return {};
    }

    if (!impl_->ensure_layout_revision())
    {
        scope.fail();
        return {frame_errc::capacity_exceeded};
    }

    if (slot == grid_slot{})
    {
        impl_->registry.remove<grid_slot>(impl_->slots[index].entity);
    }
    else
    {
        impl_->registry.emplace_or_replace<grid_slot>(impl_->slots[index].entity, slot);
    }

    impl_->subtree(index, true);
    impl_->ancestors(parent);
    ++impl_->layout_revision;
    return {};
}

/// @brief Default placement removes the sparse override through the same validation path.
frame_status element_tree::reset_grid_slot(element_handle target)
{
    return set_grid_slot(target, {});
}

/// @brief Copy relationship metadata without exposing mutable registry state.
std::optional<grid_slot> element_tree::grid_slot_for(element_handle target) const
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
    if (parent == impl::none || !std::holds_alternative<grid_layout>(impl_->at(parent).panel))
    {
        return std::nullopt;
    }

    const auto* slot = impl_->registry.try_get<grid_slot>(impl_->slots[index].entity);
    return slot ? *slot : grid_slot{};
}
} // namespace atlas::ui
