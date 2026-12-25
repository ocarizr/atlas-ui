/** @file @brief Sparse stack ordering/weight metadata follows the parent-child relationship. */
#include "stack_validation.hpp"
#include "tree_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::ui
{
/// @brief Default metadata does not require a component on every stack child.
stack_slot element_tree::impl::child_stack_slot(std::uint32_t index) const
{
    const auto* value = registry.try_get<stack_slot>(slots[index].entity);
    return value ? *value : stack_slot{};
}

/// @brief Reject invalid parent/weights before publication or revision changes.
frame_status element_tree::set_stack_slot(element_handle target, const stack_slot& slot)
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
                                             {"ui.tree.set_stack_slot", "ui.cpu"}};
    const auto index = target.index;
    const auto parent = impl_->at(index).parent;
    if (parent == impl::none || !detail::stack_panel(impl_->at(parent).panel))
    {
        scope.fail();
        return {frame_errc::invalid_request};
    }

    if (!detail::validate_stack_slot(slot))
    {
        scope.fail();
        return {frame_errc::invalid_request};
    }

    if (impl_->child_stack_slot(index) == slot)
    {
        return {};
    }

    if (!impl_->ensure_layout_revision())
    {
        scope.fail();
        return {frame_errc::capacity_exceeded};
    }

    if (slot == stack_slot{})
    {
        impl_->registry.remove<stack_slot>(impl_->slots[index].entity);
    }
    else
    {
        impl_->registry.emplace_or_replace<stack_slot>(impl_->slots[index].entity, slot);
    }

    impl_->subtree(index, true);
    impl_->ancestors(parent);
    ++impl_->layout_revision;
    return {};
}

/// @brief A reset uses the same validation and removes the nondefault sparse record.
frame_status element_tree::reset_stack_slot(element_handle target)
{
    return set_stack_slot(target, {});
}

/// @brief Copy the relationship metadata; never expose mutable registry references.
std::optional<stack_slot> element_tree::stack_slot_for(element_handle target) const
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
    return parent != impl::none && detail::stack_panel(impl_->at(parent).panel)
               ? std::optional{impl_->child_stack_slot(index)}
               : std::nullopt;
}
} // namespace atlas::ui
