/** @file @brief Sparse validated scrollbar links stay outside the controlled content subtree. */
#include "tree_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::ui
{
/// @brief Validate all values and ancestry before allocating or replacing a sparse component.
frame_status element_tree::set_scrollbar(element_handle target, const scrollbar_style& style)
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
    diagnostics::operation_measurement scope{impl_->destinations, {"ui.tree.scrollbar", "ui.cpu"}};
    const auto index = target.index;
    if (!impl_->live(style.viewport))
    {
        scope.fail();
        return {frame_errc::invalid_request};
    }

    const auto viewport = style.viewport.index;
    if (!std::holds_alternative<scroll_layout>(impl_->at(viewport).panel))
    {
        scope.fail();
        return {frame_errc::invalid_request};
    }

    for (auto current = index; current != impl::none; current = impl_->at(current).parent)
    {
        if (current == viewport)
        {
            scope.fail();
            return {frame_errc::invalid_request};
        }
    }

    for (auto current = viewport; current != impl::none; current = impl_->at(current).parent)
    {
        if (current == index)
        {
            scope.fail();
            return {frame_errc::invalid_request};
        }
    }

    if (!try_resolve_scrollbar({}, {}, style))
    {
        scope.fail();
        return {frame_errc::invalid_request};
    }

    const auto entity = impl_->slots[index].entity;
    const auto* before = impl_->registry.try_get<scrollbar_style>(entity);
    if (before && *before == style)
    {
        return {};
    }

    if (!impl_->ensure_layout_revision())
    {
        scope.fail();
        return {frame_errc::capacity_exceeded};
    }

    impl_->registry.emplace_or_replace<scrollbar_style>(entity, style);
    impl_->subtree(index, true);
    ++impl_->layout_revision;
    return {};
}

/// @brief Reset preserves ordinary element appearance and handler registrations.
frame_status element_tree::reset_scrollbar(element_handle target)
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
    diagnostics::operation_measurement scope{impl_->destinations, {"ui.tree.scrollbar", "ui.cpu"}};
    const auto index = target.index;
    if (!impl_->registry.all_of<scrollbar_style>(impl_->slots[index].entity))
    {
        return {};
    }

    if (!impl_->ensure_layout_revision())
    {
        scope.fail();
        return {frame_errc::capacity_exceeded};
    }

    impl_->registry.remove<scrollbar_style>(impl_->slots[index].entity);
    impl_->subtree(index, true);
    ++impl_->layout_revision;
    return {};
}
} // namespace atlas::ui
