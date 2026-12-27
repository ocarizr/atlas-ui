/** @file @brief Owner-affine bounded list API and explicit lifetime boundaries. */
#include "virtual_list_state.hpp"
#include <atlas/diagnostics/services.hpp>
#include <cmath>

namespace atlas::ui
{
/// @brief Validate ownership and policy, then reserve bounded realization bookkeeping.
virtual_list::impl::impl(element_tree& source_tree, input_session& source_input,
                         element_handle scroll_owner, jobs::job_dispatcher dispatcher,
                         factory build, virtual_list_limits policy,
                         std::shared_ptr<std::pmr::memory_resource> resource,
                         diagnostics::services services)
    : tree(source_tree), input(source_input), viewport(scroll_owner), create(std::move(build)),
      limits(policy),
      memory(resource ? std::move(resource)
                      : std::shared_ptr<std::pmr::memory_resource>{std::pmr::new_delete_resource(),
                                                                   [](std::pmr::memory_resource*)
                                                                   {
                                                                   }}),
      destinations(std::move(services)),
      work(std::move(dispatcher),
           frame_limits{policy.max_realized, policy.max_realized * sizeof(realized_row), 1,
                        policy.min_parallel_items, policy.grain, policy.max_chunks},
           memory, destinations),
      rows(0, memory.get()), leases(0, memory.get()),
      navigation(std::make_shared<detail::virtual_navigation>())
{
    if (!create || !policy.max_realized || policy.max_realized > 32768 ||
        policy.overscan > policy.max_realized / 2 || !policy.max_nodes_per_row ||
        !policy.max_bindings_per_row || policy.max_bindings_per_row > policy.max_nodes_per_row)
    {
        initial = {frame_errc::invalid_request};
        return;
    }

    const auto container = tree.panel(viewport);
    const auto* scroll = std::get_if<scroll_layout>(&container);
    if (!scroll || !scroll->vertical || scroll->horizontal || tree.first_child(viewport).generation)
    {
        initial = {frame_errc::invalid_request};
        return;
    }

    initial = detail::input_edit::require_idle(input, viewport.session);
    if (!initial)
    {
        return;
    }

    if (!detail::preparation_limit::admit(memory.get()))
    {
        initial = {frame_errc::storage_exhausted};
        return;
    }

    rows.reserve(policy.max_realized);
    leases.reserve(policy.max_realized);
}

/// @brief Reject worker access, foreign owners and reentrant realization.
frame_status virtual_list::impl::check() const
{
    if (!initial)
    {
        return initial;
    }

    if (!jobs::is_coordinator_thread() || owner != std::this_thread::get_id() || busy ||
        !navigation->active)
    {
        return {owner == std::this_thread::get_id() ? frame_errc::invalid_state
                                                    : frame_errc::wrong_thread};
    }

    return {};
}

/// @brief Compose a bounded list over borrowed tree, input and shared dispatcher.
virtual_list::virtual_list(element_tree& tree, input_session& input, element_handle viewport,
                           jobs::job_dispatcher dispatcher, factory create,
                           virtual_list_limits limits,
                           std::shared_ptr<std::pmr::memory_resource> memory,
                           diagnostics::services destinations)
    : impl_(std::make_unique<impl>(tree, input, viewport, std::move(dispatcher), std::move(create),
                                   limits, std::move(memory), std::move(destinations)))
{
}

/// @brief Make retained navigation handlers inert without invoking lifecycle callbacks.
virtual_list::~virtual_list()
{
    if (impl_->owner != std::this_thread::get_id() || impl_->busy)
    {
        return;
    }

    impl_->navigation->active = false;
}

/// @brief Guard owner-thread staging and profile complete joined realization latency.
frame_status virtual_list::initialization() const noexcept
{
    return impl_->initial;
}

/// @brief Refuse malformed sources before reading retained geometry.
frame_status virtual_list::update(std::shared_ptr<const item_source> source, float viewport_height,
                                  const jobs::job_options& options)
{
    if (const auto status = impl_->check(); !status)
    {
        return status;
    }

    if (!source || !source->valid() || !std::isfinite(viewport_height) || viewport_height < 0 ||
        !std::isfinite(source->extent()) || source->extent() < 0)
    {
        return {frame_errc::invalid_request};
    }

    const auto panel = impl_->tree.panel(impl_->viewport);
    const auto* scroll = std::get_if<scroll_layout>(&panel);
    if (!scroll || !scroll->vertical || scroll->horizontal)
    {
        return {frame_errc::invalid_request};
    }

    const detail::virtual_guard guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations, {"ui.virtual.update", "ui.cpu"}};
    const auto status = impl_->publish(std::move(source), viewport_height, options);
    if (!status)
    {
        scope.fail();
    }

    return status;
}

/// @brief Queue a logical key for realization and reveal at the next boundary.
frame_status virtual_list::request_focus(item_key key)
{
    if (const auto status = impl_->check(); !status)
    {
        return status;
    }

    if (!key)
    {
        return {frame_errc::invalid_request};
    }

    impl_->navigation->pending = key;
    return {};
}

/// @brief Restore physical focus only after the host captures current realized geometry.
frame_status virtual_list::restore_focus()
{
    if (const auto status = impl_->check(); !status)
    {
        return status;
    }

    if (!impl_->navigation->focused)
    {
        return {};
    }

    auto target = impl_->viewport;
    const auto current_focus = impl_->input.focused();
    for (const auto& row : impl_->rows)
    {
        if (row.item.key == impl_->navigation->focused)
        {
            if (row.item.offset >= impl_->previous_offset + impl_->previous_height ||
                row.item.offset + row.item.height <= impl_->previous_offset)
            {
                break;
            }

            for (auto current = current_focus; impl_->tree.contains(current);
                 current = impl_->tree.parent(current))
            {
                if (current == row.ticket.root)
                {
                    return {};
                }
            }

            target = row.ticket.root;
            break;
        }
    }

    if (impl_->input.can_focus(target) && impl_->input.focused() != target)
    {
        const detail::virtual_guard guard{impl_->navigation->restoring};
        return impl_->input.focus(target);
    }

    return {};
}

/// @brief Observe logical focus independently of current physical realization.
item_key virtual_list::focused_item() const
{
    if (!impl_->check())
    {
        return {};
    }

    return impl_->navigation->focused;
}

/// @brief Reject ambiguous action IDs before replacing logical navigation bindings.
frame_status virtual_list::configure_navigation(scroll_navigation_actions actions)
{
    if (const auto status = impl_->check(); !status)
    {
        return status;
    }

    const std::array values{actions.previous, actions.next, actions.first, actions.last};
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        for (std::size_t j = i + 1; j < values.size(); ++j)
        {
            if (values[i] && values[i] == values[j])
            {
                return {frame_errc::invalid_request};
            }
        }
    }

    impl_->navigation->actions = actions;
    return {};
}

/// @brief Reject late results from removed, rebound or failed binding attempts.
bool virtual_list::accepts(row_ticket ticket) const
{
    if (!impl_->check())
    {
        return {};
    }

    return impl_->tree.contains(ticket.root) && std::any_of(impl_->rows.begin(), impl_->rows.end(),
                                                            [ticket](const auto& row)
                                                            {
                                                                return row.ticket == ticket;
                                                            });
}

/// @brief Borrow logical-order row records until the next successful publication.
std::span<const realized_row> virtual_list::rows() const
{
    if (!impl_->check())
    {
        return {};
    }

    return impl_->rows;
}

/// @brief Read the last successful bounded publication accounting.
virtual_list_statistics virtual_list::statistics() const
{
    if (!impl_->check())
    {
        return {};
    }

    return impl_->stats;
}

/// @brief Atomically remove owned rows and retire their interaction registrations.
frame_status virtual_list::detach()
{
    if (const auto status = impl_->check(); !status)
    {
        return status;
    }

    detail::input_edit bindings{impl_->input};
    if (!bindings.status())
    {
        return bindings.status();
    }

    detail::tree_edit edit{impl_->tree};
    if (!edit.status())
    {
        return edit.status();
    }

    for (const auto& lease : impl_->leases)
    {
        for (auto target : lease->bindings)
        {
            bindings.retire(target);
        }
    }

    if (impl_->content.generation)
    {
        if (const auto status = edit.draft().remove(edit.staged(impl_->content)); !status)
        {
            return status;
        }

        bindings.retire(impl_->viewport);
    }

    if (const auto status = edit.commit(); !status)
    {
        return status;
    }

    bindings.commit();
    impl_->content = {};
    impl_->rows.clear();
    impl_->leases.clear();
    impl_->navigation->source.reset();
    impl_->navigation->focused = 0;
    impl_->navigation->pending.reset();
    return {};
}
} // namespace atlas::ui
