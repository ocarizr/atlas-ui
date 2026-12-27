/** @file @brief Bounded row replacement and exact canvas placement before atomic publication. */
#include "virtual_list_state.hpp"
#include <cmath>

namespace atlas::ui
{
namespace
{
/// @brief Strict row boxes keep application child sizing from changing logical source geometry.
frame_status position_row(element_tree& tree, element_handle target, const logical_item& item)
{
    auto style = tree.layout(target);
    style.margin = {};
    style.constraints.minimum.height = item.height;
    style.constraints.maximum.height = item.height;
    style.intrinsic.height = item.height;
    if (const auto status = tree.set_layout(target, style); !status)
    {
        return status;
    }

    canvas_slot slot;
    slot.horizontal.anchor_max = 1;
    slot.horizontal.sizing = canvas_sizing::stretch;
    slot.vertical.offset_min = item.offset;
    return tree.set_canvas_slot(target, slot);
}
} // namespace

/// @brief Retire obsolete rows and prepare the shared scroll canvas in the private draft.
frame_status virtual_list::impl::prepare_canvas(element_handle& canvas, detail::tree_edit& edit,
                                                detail::input_edit& bindings,
                                                std::span<const realized_row> plan, float extent)
{
    auto& draft = edit.draft();
    const auto parent = edit.staged(viewport);
    if (!parent.generation)
    {
        return {frame_errc::invalid_request};
    }

    canvas = content.generation ? edit.staged(content) : draft.create(parent);
    if (!canvas.generation)
    {
        return {frame_errc::capacity_exceeded};
    }

    if (!content.generation)
    {
        if (const auto status = draft.set_panel(canvas, canvas_layout{}); !status)
        {
            return status;
        }

        if (const auto status =
                bindings.add(viewport, detail::navigation_handler(navigation), {true, true, true});
            !status)
        {
            return status;
        }

        if (const auto status = bindings.manage_anchor(viewport); !status)
        {
            return status;
        }
    }

    auto style = draft.layout(canvas);
    style.intrinsic.height = extent;
    if (const auto status = draft.set_layout(canvas, style); !status)
    {
        return status;
    }

    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        const auto& previous = rows[i];
        const bool keep = std::any_of(plan.begin(), plan.end(),
                                      [&](const auto& row)
                                      {
                                          return row.item.key == previous.item.key &&
                                                 row.item.revision == previous.item.revision;
                                      });
        if (!keep)
        {
            for (auto target : leases[i]->bindings)
            {
                bindings.retire(target);
            }

            if (const auto status = draft.remove(edit.staged(previous.ticket.root)); !status)
            {
                return status;
            }
        }
    }

    return {};
}

/// @brief Replace expired row generations and place retained rows using exact logical extents.
frame_status
virtual_list::impl::stage(element_handle& candidate, detail::tree_edit& edit,
                          detail::input_edit& bindings, std::span<realized_row> plan, float extent,
                          std::pmr::vector<std::shared_ptr<detail::row_lease>>& retained)
{
    auto& draft = edit.draft();
    element_handle canvas;
    if (const auto status = prepare_canvas(canvas, edit, bindings, plan, extent); !status)
    {
        return status;
    }

    float previous_end = 0;
    std::pmr::vector<element_handle> ordered(0, memory.get());
    ordered.reserve(plan.size());
    for (auto& row : plan)
    {
        if (!row.item.key || !std::isfinite(row.item.offset) || row.item.offset < previous_end ||
            !std::isfinite(row.item.height) || row.item.height <= 0 ||
            row.item.offset + row.item.height > extent)
        {
            return {frame_errc::invalid_request};
        }

        previous_end = row.item.offset + row.item.height;
        const auto old = std::find_if(rows.begin(), rows.end(),
                                      [&](const auto& value)
                                      {
                                          return value.item.key == row.item.key &&
                                                 value.item.revision == row.item.revision;
                                      });
        if (old != rows.end())
        {
            row.ticket = old->ticket;
            retained.push_back(leases[static_cast<std::size_t>(old - rows.begin())]);
        }
        else
        {
            if (serial == std::numeric_limits<std::uint64_t>::max())
            {
                return {frame_errc::capacity_exceeded};
            }

            const auto before = draft.size();
            const auto root = draft.create(canvas);
            if (!root.generation)
            {
                return {frame_errc::capacity_exceeded};
            }

            if (!detail::preparation_limit::admit(memory.get()))
            {
                return {frame_errc::storage_exhausted};
            }

            row.ticket = {row.item.key, ++serial, edit.published(root)};
            auto lease = std::make_shared<detail::row_lease>(memory);
            detail::row_builder builder{edit, bindings, row, root, lease, navigation, limits};
            if (const auto status = builder.build(create); !status)
            {
                return status;
            }

            if (draft.size() - before > limits.max_nodes_per_row)
            {
                return {frame_errc::capacity_exceeded};
            }

            retained.push_back(std::move(lease));
        }

        if (const auto status = position_row(draft, edit.staged(row.ticket.root), row.item);
            !status)
        {
            return status;
        }

        ordered.push_back(edit.staged(row.ticket.root));
    }

    if (const auto status = edit.order_children(canvas, ordered); !status)
    {
        return status;
    }

    candidate = edit.published(canvas);
    return candidate.generation ? frame_status{} : frame_status{frame_errc::invalid_request};
}
} // namespace atlas::ui
