/** @file @brief Iterative immutable forest preparation with exact geometry-input copies. */
#include "layout_state.hpp"
#include "preparation_limit.hpp"
#include <algorithm>

namespace atlas::ui::detail
{
namespace
{
/// @brief Index captured identities once, before following any relationship.
std::optional<std::pmr::vector<std::uint32_t>> map_records(const element_snapshot& snapshot,
                                                           std::pmr::memory_resource* memory)
{
    const auto elements = snapshot.elements();
    std::size_t slots = 0;
    for (const auto& element : elements)
    {
        slots = std::max(slots, std::size_t{element.target.index} + 1);
    }

    if (slots > 65536)
    {
        return std::nullopt;
    }

    auto records = std::pmr::vector<std::uint32_t>(slots, no_layout_node, memory);
    for (std::uint32_t index = 0; index < elements.size(); ++index)
    {
        const auto target = elements[index].target;
        if (target.session != snapshot.session() || target.generation == 0 ||
            records[target.index] != no_layout_node)
        {
            return std::nullopt;
        }

        records[target.index] = index;
    }

    return records;
}

/// @brief Copy only geometry inputs and sparse placement overrides into one independent branch.
template <class Link>
void append_nodes(layout_source& source, const element_snapshot& snapshot,
                  std::span<const std::uint32_t> order, const Link& link)
{
    const auto elements = snapshot.elements();
    source.nodes.reserve(order.size());
    for (const auto index : order)
    {
        const auto& value = elements[index];
        auto slot_index = no_layout_node;
        const auto overrides = snapshot.canvas_slots();
        const auto slot = std::lower_bound(overrides.begin(), overrides.end(), value.target.index,
                                           [](const canvas_slot_record& entry, std::uint32_t slot)
                                           {
                                               return entry.target.index < slot;
                                           });
        if (slot != overrides.end() && slot->target == value.target)
        {
            slot_index = static_cast<std::uint32_t>(source.slots.size());
            source.slots.push_back(slot->slot);
        }

        const auto stack_overrides = snapshot.stack_slots();
        const auto stack =
            std::lower_bound(stack_overrides.begin(), stack_overrides.end(), value.target.index,
                             [](const stack_slot_record& entry, std::uint32_t index)
                             {
                                 return entry.target.index < index;
                             });
        if (stack != stack_overrides.end() && stack->target == value.target)
        {
            slot_index = static_cast<std::uint32_t>(source.stack_slots.size());
            source.stack_slots.push_back(stack->slot);
        }

        source.nodes.push_back({value.target, link(value.parent), link(value.first_child),
                                link(value.next_sibling), value.panel, slot_index, value.layout,
                                value.requested.width, value.requested.height,
                                value.requested.width_fixed, value.requested.height_fixed});
        if (auto* scroll = std::get_if<scroll_layout>(&source.nodes.back().panel))
        {
            scroll->offset = {}; // Presentation is published separately from numeric layout.
        }

        const auto boundaries = snapshot.boundaries();
        const auto boundary =
            std::lower_bound(boundaries.begin(), boundaries.end(), value.target.index,
                             [](const boundary_record& entry, std::uint32_t slot)
                             {
                                 return entry.target.index < slot;
                             });
        if (boundary != boundaries.end() && boundary->target == value.target)
        {
            const auto append =
                [&](const std::optional<boundary_relation>& relation, bool horizontal)
            {
                if (relation)
                {
                    source.boundaries.push_back(
                        {link(value.target), link(relation->source), horizontal, *relation});
                }
            };
            append(boundary->boundaries.horizontal, true);
            append(boundary->boundaries.vertical, false);
        }
    }
}

/// @brief Collect an immutable subtree iteratively and reject cycles before copying links.
template <class Lookup>
bool collect_tree(const element_snapshot& snapshot, std::uint32_t root, const Lookup& lookup,
                  std::pmr::vector<std::uint32_t>& local, std::pmr::vector<unsigned char>& visited,
                  std::pmr::vector<std::uint32_t>& order)
{
    const auto elements = snapshot.elements();
    order.clear();
    auto current = root;
    while (true)
    {
        if (current == no_layout_node || visited[current])
        {
            return false;
        }

        visited[current] = 1;
        local[current] = static_cast<std::uint32_t>(order.size());
        order.push_back(current);
        if (elements[current].first_child != element_handle{})
        {
            current = lookup(elements[current].first_child);
            continue;
        }

        std::size_t climbed = 0;
        while (current != root && elements[current].next_sibling == element_handle{})
        {
            current = lookup(elements[current].parent);
            if (current == no_layout_node || ++climbed > elements.size())
            {
                return false;
            }
        }

        if (current == root)
        {
            break;
        }

        current = lookup(elements[current].next_sibling);
    }

    return true;
}
} // namespace

/// @brief Only a tree-created snapshot can supply input; validate identities before local indexing.
layout_forest prepare_layout(const element_snapshot& snapshot,
                             const std::shared_ptr<std::pmr::memory_resource>& memory)
{
    layout_forest result{memory.get()};
    const auto elements = snapshot.elements();
    if (!preparation_limit::admit(memory.get()))
    {
        result.status = {frame_errc::storage_exhausted};
        return result;
    }

    auto records = map_records(snapshot, memory.get());
    if (!records)
    {
        result.status = {frame_errc::invalid_request};
        return result;
    }

    result.records = std::move(*records);
    const auto lookup = [&](element_handle handle)
    {
        if (handle == element_handle{})
        {
            return no_layout_node;
        }

        if (handle.index >= result.records.size() ||
            result.records[handle.index] == no_layout_node ||
            elements[result.records[handle.index]].target != handle)
        {
            result.status = {frame_errc::invalid_request};
            return no_layout_node;
        }

        return result.records[handle.index];
    };
    if (!preparation_limit::admit(memory.get()))
    {
        result.status = {frame_errc::storage_exhausted};
        return result;
    }

    std::pmr::vector<std::uint32_t> local(elements.size(), no_layout_node, memory.get());
    std::pmr::vector<unsigned char> visited(elements.size(), 0, memory.get());
    std::pmr::vector<std::uint32_t> order(0, memory.get());
    order.reserve(elements.size());
    std::size_t total = 0;
    for (std::uint32_t root = 0; root < elements.size(); ++root)
    {
        if (elements[root].parent != element_handle{})
        {
            continue;
        }

        if (!collect_tree(snapshot, root, lookup, local, visited, order))
        {
            result.status = {frame_errc::invalid_request};
            return result;
        }

        if (!preparation_limit::admit(memory.get()))
        {
            result.status = {frame_errc::storage_exhausted};
            return result;
        }

        auto source = std::make_shared<layout_source>(memory);
        const auto link = [&](element_handle handle)
        {
            const auto index = lookup(handle);
            return index == no_layout_node ? no_layout_node : local[index];
        };
        append_nodes(*source, snapshot, order, link);
        if (!result.status)
        {
            return result;
        }

        result.status = resolve_grid_children(*source, snapshot);
        if (!result.status)
        {
            return result;
        }

        order_stack_children(*source);
        result.status = order_boundary_children(*source);
        if (!result.status)
        {
            return result;
        }

        total += order.size();
        result.roots.push_back(std::move(source));
    }

    if (total != elements.size())
    {
        result.status = {frame_errc::invalid_request};
        return result;
    }

    return result;
}
} // namespace atlas::ui::detail
