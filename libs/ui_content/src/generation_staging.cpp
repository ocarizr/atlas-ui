/** @file @brief Stage retained and fresh generation entries inside one bounded transaction. */
#include "generation_plan.hpp"
#include <algorithm>
#include <limits>

namespace atlas::ui_content::detail
{
/// @brief Source count and authored policy determine exact logical cells without geometry
/// assumptions.
std::size_t generation_count(const generation_host& host, const mvvm::collection_view& source)
{
    if (host.policy.capacity == generation_capacity::dynamic)
    {
        return source.size();
    }

    return host.policy.empty == empty_cell_policy::explicit_cells
               ? host.policy.count
               : std::min(source.size(), host.policy.count);
}

/// @brief Present insertion identity and absent slot identity inhabit separate namespaces.
bool same_cell(const entry_ticket& ticket, std::optional<mvvm::item_handle> item, std::size_t slot)
{
    return ticket.item == item && (item.has_value() || ticket.empty_slot == slot);
}

/// @brief Retire complete old subtrees and remember the removed logical focus index.
std::optional<std::size_t> retire_generation(generation_candidate& candidate,
                                             ui::subtree_transaction& edit,
                                             std::span<const ui::element_handle> focused_ancestors)
{
    auto& host = candidate.host;
    std::optional<std::size_t> removed_focus;
    for (std::size_t old_index = 0; old_index < host.entries.size(); ++old_index)
    {
        const auto& old = host.entries[old_index];
        bool keep = false;
        for (std::size_t i = candidate.range.first; i < candidate.range.last; ++i)
        {
            const auto item = i < candidate.source.size() ? std::optional{candidate.source.item(i)}
                                                          : std::nullopt;
            keep |= same_cell(old->ticket, item, i);
        }

        if (keep)
        {
            continue;
        }

        if (std::ranges::any_of(focused_ancestors,
                                [&old](const auto target)
                                {
                                    return target == old->ticket.root;
                                }))
        {
            removed_focus = old_index;
        }

        for (const auto binding : old->bindings)
        {
            if (!edit.retire(binding))
            {
                candidate.rejected = true;
                return {};
            }
        }

        if (!edit.tree().remove(edit.staged(old->cell.generation ? old->cell : old->ticket.root)))
        {
            candidate.rejected = true;
            return {};
        }
    }

    return removed_focus;
}

namespace
{
/// @brief Run entry callbacks only while all preceding authoring and binding steps succeeded.
bool configure_entry(generation_host& host, entry_draft& draft, entry_context& context)
{
    if (draft.creating)
    {
        const auto before = draft.edit.tree().size();
        if (host.factory.create)
        {
            host.factory.create(context);
            if (draft.rejected)
            {
                return false;
            }
        }

        if (!draft.entry->root_bound && context.item())
        {
            context.bind(context.root(), {}, {true, true, true});
            if (draft.rejected)
            {
                return false;
            }
        }

        const auto after = draft.edit.tree().size();
        if (after < before || (after - before) >= draft.limits.max_nodes_per_cell)
        {
            return false;
        }

        draft.entry->nodes = after - before + 1;
    }

    if (host.factory.refresh)
    {
        host.factory.refresh(context);
    }

    return !draft.rejected && draft.edit.valid();
}
} // namespace

/// @brief Prepare complete entry state, scoped bindings and source order before publication.
std::optional<ui::element_handle>
stage_generation(generation_candidate& candidate, ui::subtree_transaction& edit,
                 const generation_limits& limits, std::uint64_t session, std::uint64_t& serial,
                 std::span<const ui::element_handle> focused_ancestors)
{
    auto& host = candidate.host;
    const auto count = candidate.range.size();
    candidate.entries.reserve(count);
    candidate.tickets.reserve(count);
    candidate.selection.reserve(host.selection.size());
    for (const auto item : host.selection)
    {
        if (detail::generation_contains(candidate.source, item))
        {
            candidate.selection.push_back(item);
        }
    }

    const auto parent = stage_generation_canvas(candidate, edit);
    if (!edit.tree().contains(parent))
    {
        candidate.rejected = true;
        return {};
    }

    const auto removed_focus = retire_generation(candidate, edit, focused_ancestors);
    if (candidate.rejected)
    {
        return {};
    }

    std::pmr::vector<ui::element_handle> ordered(0, candidate.entries.get_allocator().resource());
    ordered.reserve(count);
    for (std::size_t i = candidate.range.first; i < candidate.range.last; ++i)
    {
        const auto item =
            i < candidate.source.size() ? std::optional{candidate.source.item(i)} : std::nullopt;
        const auto old = std::find_if(host.entries.begin(), host.entries.end(),
                                      [item, i](const auto& entry)
                                      {
                                          return same_cell(entry->ticket, item, i);
                                      });
        const bool creating = old == host.entries.end();
        auto entry = creating ? std::make_shared<detail::generation_entry>() : *old;
        const auto cell =
            host.virtualized ? stage_generation_cell(candidate, edit, i, entry) : parent;
        if (!edit.tree().contains(cell))
        {
            candidate.rejected = true;
            return {};
        }

        if (creating)
        {
            if (serial == std::numeric_limits<std::uint64_t>::max())
            {
                candidate.rejected = true;
                return {};
            }

            const auto root = edit.tree().create(cell);
            if (!root.generation)
            {
                candidate.rejected = true;
                return {};
            }

            entry->ticket = {session, candidate.id, ++serial, item, i, edit.published(root)};
            if (host.virtualized)
            {
                entry->cell = edit.published(cell);
                entry->navigation = host.virtualized->navigation;
            }
        }

        detail::entry_draft draft{edit, candidate.source, entry, limits, creating, host.placement};
        entry_context context{draft};
        if (!configure_entry(host, draft, context))
        {
            candidate.rejected = true;
            return {};
        }

        candidate.entries.push_back(entry);
        candidate.tickets.push_back(entry->ticket);
        ordered.push_back(entry->cell.generation ? cell : context.root());
    }

    if (!edit.order_children(parent, ordered))
    {
        candidate.rejected = true;
        return {};
    }

    if (removed_focus && !host.virtualized)
    {
        const auto available = std::min(count, candidate.source.size());
        return available ? candidate.tickets[std::min(*removed_focus, available - 1)].root
                         : host.target;
    }

    return {};
}
} // namespace atlas::ui_content::detail
