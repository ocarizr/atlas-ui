/** @file @brief Exact clipped cell geometry shares the generator's all-host publication. */
#include "generation_plan.hpp"

#include <algorithm>

namespace atlas::ui_content::detail
{
/// @brief One canvas represents the entire logical extent without hidden measurement widgets.
ui::element_handle stage_generation_canvas(generation_candidate& candidate,
                                           ui::subtree_transaction& edit)
{
    auto& host = candidate.host;
    if (!host.virtualized)
    {
        return edit.staged(host.target);
    }

    const auto& state = *host.virtualized;
    const auto viewport = edit.staged(host.target);
    auto content =
        state.content.generation ? edit.staged(state.content) : edit.tree().create(viewport);
    if (!state.content.generation)
    {
        edit.tree().set_panel(content, ui::canvas_layout{});
        edit.bind(viewport, generation_navigation_handler(state.navigation), {true, true, true});
        edit.manage_scroll_anchor(viewport);
    }

    auto style = edit.tree().layout(content);
    style.intrinsic.height = candidate.geometry->extent();
    edit.tree().set_layout(content, style);
    auto scroll = std::get<ui::scroll_layout>(edit.tree().panel(viewport));
    scroll.offset.y = candidate.offset;
    edit.tree().set_panel(viewport, scroll);
    candidate.content = edit.published(content);
    return content;
}

/// @brief Clip an ordinary nested widget inside an authoritative outer logical cell box.
ui::element_handle stage_generation_cell(generation_candidate& candidate,
                                         ui::subtree_transaction& edit, std::size_t index,
                                         const std::shared_ptr<generation_entry>& retained)
{
    const auto root = retained->cell.generation
                          ? edit.staged(retained->cell)
                          : edit.tree().create(edit.staged(candidate.content));
    const auto item = candidate.geometry->item(index);
    auto style = edit.tree().layout(root);
    style.margin = {};
    style.constraints.minimum.height = item.height;
    style.constraints.maximum.height = item.height;
    style.intrinsic.height = item.height;
    edit.tree().set_layout(root, style);
    auto paint = edit.tree().paint(root);
    paint.clip = true;
    edit.tree().set_paint(root, paint);
    ui::canvas_slot slot;
    slot.horizontal.anchor_max = 1;
    slot.horizontal.sizing = ui::canvas_sizing::stretch;
    slot.vertical.offset_min = item.offset;
    edit.tree().set_canvas_slot(root, slot);
    return root;
}

/// @brief Swap prepared geometry after the shared tree/input transaction has committed.
void commit_generation_window(generation_candidate& candidate)
{
    auto& host = candidate.host;
    host.stats = {candidate.logical, candidate.range.first, host.entries.size(), candidate.offset,
                  candidate.geometry ? candidate.geometry->extent() : 0};
    for (std::size_t i = 0; i < host.entries.size(); ++i)
    {
        host.entries[i]->index = candidate.range.first + i;
    }

    if (!host.virtualized)
    {
        return;
    }

    auto& state = *host.virtualized;
    auto& navigation = *state.navigation;
    state.geometry = candidate.geometry;
    state.content = candidate.content;
    state.height = state.requested_height;
    navigation.source = candidate.source;
    if (navigation.focused != candidate.focused)
    {
        navigation.descendant.clear();
    }

    navigation.restore_empty = navigation.focused.has_value() && !candidate.focused;
    navigation.focused = candidate.focused;
    navigation.index = candidate.focus_index;
    navigation.available = std::min(candidate.logical, candidate.source.size());
    navigation.pending.reset();
}
} // namespace atlas::ui_content::detail
