/** @file @brief Owner-guarded sparse relationship authoring and bounded cycle preflight. */
#include "boundary_validation.hpp"
#include "tree_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::ui
{
/// @brief Empty dependency metadata is implicit for every element.
layout_boundaries element_tree::impl::child_boundaries(std::uint32_t index) const
{
    const auto* value = registry.try_get<layout_boundaries>(slots[index].entity);
    return value ? *value : layout_boundaries{};
}

/// @brief Walk source dependencies, not hierarchy descendants, using bounded owner scratch.
frame_status element_tree::impl::validate_boundaries(std::uint32_t index,
                                                     const layout_boundaries& value)
{
    if (!detail::validate_boundary_values(value, child_slot(index)))
    {
        return {frame_errc::invalid_request};
    }

    if (value == layout_boundaries{})
    {
        return {};
    }

    const auto parent = at(index).parent;
    const auto* canvas = parent == none ? nullptr : std::get_if<canvas_layout>(&at(parent).panel);
    if (!canvas || canvas->measure != canvas_measure::intrinsic)
    {
        return {frame_errc::invalid_request};
    }

    if (!detail::preparation_limit::admit(memory.get()))
    {
        return {frame_errc::storage_exhausted};
    }

    std::pmr::vector<unsigned char> visited(slots.size(), 0, memory.get());
    work.clear();
    const auto append = [&](const std::optional<boundary_relation>& relation)
    {
        if (!relation)
        {
            return true;
        }

        const auto source = require(relation->source);
        if (source == none || source == index)
        {
            return false;
        }

        if (at(source).parent != parent)
        {
            return false;
        }

        if (!visited[source])
        {
            visited[source] = 1;
            work.push_back(source);
        }

        return true;
    };
    if (!append(value.horizontal) || !append(value.vertical))
    {
        return {frame_errc::invalid_request};
    }

    for (std::size_t cursor = 0; cursor < work.size(); ++cursor)
    {
        const auto dependencies = child_boundaries(work[cursor]);
        if (!append(dependencies.horizontal) || !append(dependencies.vertical))
        {
            return {frame_errc::invalid_request};
        }
    }

    return {};
}

/// @brief Validation/allocation precede revision publication; identical writes remain no-ops.
frame_status element_tree::set_boundaries(element_handle target, const layout_boundaries& value)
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
                                             {"ui.tree.set_boundaries", "ui.cpu"}};
    const auto index = target.index;
    if (value == impl_->child_boundaries(index))
    {
        return {};
    }

    if (const auto status = impl_->validate_boundaries(index, value); !status)
    {
        scope.fail();
        return status;
    }

    if (!impl_->ensure_layout_revision())
    {
        scope.fail();
        return {frame_errc::capacity_exceeded};
    }

    if (value == layout_boundaries{})
    {
        impl_->registry.remove<layout_boundaries>(impl_->slots[index].entity);
    }
    else
    {
        impl_->registry.emplace_or_replace<layout_boundaries>(impl_->slots[index].entity, value);
    }

    impl_->subtree(index, true);
    impl_->ancestors(impl_->at(index).parent);
    ++impl_->layout_revision;
    return {};
}

/// @brief Reset is allowed for any live element, including one without a canvas parent.
frame_status element_tree::reset_boundaries(element_handle target)
{
    return set_boundaries(target, {});
}

/// @brief Return a copy without exposing the registry or mutable source ownership.
layout_boundaries element_tree::boundaries(element_handle target) const
{
    if (!access())
    {
        return {};
    }

    if (!impl_->live(target))
    {
        return {};
    }

    return impl_->child_boundaries(target.index);
}

/// @brief Reject inaccessible or stale targets without exposing default state as live data.
std::optional<layout_boundaries> element_tree::try_boundaries(element_handle target) const
{
    if (!contains(target))
    {
        return std::nullopt;
    }

    return boundaries(target);
}
} // namespace atlas::ui
