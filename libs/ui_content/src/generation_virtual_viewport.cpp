/** @file @brief Viewport measurements, logical focus requests and published virtual observation. */
#include "generation_state.hpp"
#include <cmath>

#include <algorithm>

namespace atlas::ui_content
{
namespace
{
/// @brief Restore flags even when a user focus handler throws during normal owner routing.
struct focus_guard
{
    bool& state; ///< Borrowed owner flag.

    explicit focus_guard(bool& value) : state(value)
    {
        state = true;
    } ///< Enter one proxy change.

    ~focus_guard()
    {
        state = false;
    } ///< Preserve the next user-originated focus change.
};

/// @brief An unrealized/offscreen item focuses the viewport without losing its logical bookmark.
void restore_virtual_focus(detail::generation_host& host, ui::element_tree& tree,
                           ui::input_session& input)
{
    if (!host.virtualized)
    {
        return;
    }

    auto& state = *host.virtualized;
    auto& navigation = *state.navigation;
    if ((!navigation.focused && !navigation.restore_empty) || !state.geometry)
    {
        return;
    }

    auto target = host.target;
    if (navigation.focused && navigation.index >= host.stats.first &&
        navigation.index - host.stats.first < host.entries.size())
    {
        const auto cell = state.geometry->item(navigation.index);
        if (cell.offset < host.stats.offset + state.height &&
            cell.offset + cell.height > host.stats.offset)
        {
            const auto& entry = *host.entries[navigation.index - host.stats.first];
            for (auto current = input.focused(); tree.contains(current);
                 current = tree.parent(current))
            {
                if (current == entry.ticket.root)
                {
                    return;
                }
            }

            const auto named = entry.names.find(navigation.descendant);
            target = named == entry.names.end() ? entry.ticket.root : named->second;
            if (!input.can_focus(target))
            {
                target = entry.ticket.root;
            }

            if (!input.can_focus(target))
            {
                target = host.target;
            }
        }
    }

    if (input.can_focus(target) && input.focused() != target)
    {
        const focus_guard guard{navigation.restoring};
        input.focus(target);
    }

    navigation.restore_empty = false;
}
} // namespace

/// @brief A pending measurement changes no live geometry until the shared publication succeeds.
void generation_session::set_viewport(std::size_t id, ui::layout_extent viewport)
{
    const auto height = viewport.height;
    auto& host = impl_->host(id);
    if (!host.virtualized || !std::isfinite(height) || height < 0)
    {
        throw std::invalid_argument("invalid virtual generation viewport height");
    }

    if (host.virtualized->requested_height != height)
    {
        host.virtualized->requested_height = height;
        host.dirty->value = true;
    }
}

/// @brief Logical count and extent describe only the last completely committed publication.
generation_statistics generation_session::statistics(std::size_t id) const
{
    return impl_->host(id).stats;
}

/// @brief Validate the complete source insertion before queuing reveal at the next safe boundary.
void generation_session::request_focus(std::size_t id, mvvm::item_handle item)
{
    auto& host = impl_->host(id);
    if (!host.virtualized)
    {
        throw std::invalid_argument("logical reveal requires virtual generation");
    }

    const auto source =
        host.model ? host.model->capture(host.collection) : host.pending.value_or(host.source);
    const auto count = host.policy.capacity == generation_capacity::fixed
                           ? std::min(host.policy.count, source.size())
                           : source.size();
    const auto position = detail::generation_position(source, item, count);
    if (!position)
    {
        throw std::invalid_argument("logical focus item is absent or excluded");
    }

    host.virtualized->navigation->pending = item;
    host.virtualized->navigation->pending_index = *position;
    host.dirty->value = true;
}

/// @brief Selection/focus identity is never derived from geometry-only ordinal keys.
std::optional<mvvm::item_handle> generation_session::focused(std::size_t id) const
{
    const auto& host = impl_->host(id);
    return host.virtualized ? host.virtualized->navigation->focused : std::nullopt;
}

/// @brief Host applications can share the existing input action namespace with virtual navigation.
void generation_session::configure_navigation(std::size_t id, ui::scroll_navigation_actions actions)
{
    auto& host = impl_->host(id);
    if (!host.virtualized)
    {
        throw std::invalid_argument("virtual navigation requires a virtual host");
    }

    host.virtualized->navigation->actions = actions;
}

/// @brief Restore ordinary fallback first, then each independently bookmarked virtual host.
void generation_session::restore_focus()
{
    impl_->check();
    if (impl_->restore)
    {
        impl_->input.focus(impl_->input.can_focus(impl_->pending_focus) ? impl_->pending_focus
                                                                        : ui::element_handle{});
        impl_->restore = false;
    }

    for (const auto& host : impl_->hosts)
    {
        restore_virtual_focus(*host, impl_->tree, impl_->input);
    }
}
} // namespace atlas::ui_content
