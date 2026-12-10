/** @file @brief Bounded responsive hierarchy, inspector, and toolbar descriptions. */
#include "panels.hpp"
#include <algorithm>
#include <format>
#include <map>

namespace atlas::editor
{
namespace
{
constexpr std::array<float, 4> panel_color{0.075f, 0.105f, 0.15f, 1};  ///< Panel background.
constexpr std::array<float, 4> button_color{0.14f, 0.21f, 0.30f, 1};   ///< Interactive control.
constexpr std::array<float, 4> selected_color{0.18f, 0.37f, 0.55f, 1}; ///< Selection accent.
constexpr std::array<float, 4> clear_color{0, 0, 0, 0};                ///< Text-only label.

/// @brief Add a clickable caption without retaining a callback in the panel description.
void button(panel_plan& result, ui::layout_rect bounds, std::string caption, control_kind kind)
{
    result.controls.push_back({bounds, button_color, std::move(caption), {kind, {}}});
}

/// @brief Lay out one page while computing indentation from stable parent IDs.
void hierarchy(panel_plan& result, const document_session& session, ui::layout_rect bounds,
               std::size_t page, std::size_t rows, bool typed)
{
    const auto& elements = session.document().elements;
    const auto last_page = (elements.size() - 1) / rows;
    const auto first = std::min(page, last_page) * rows;
    std::map<std::string_view, std::size_t> depths;
    for (std::size_t i = 0; i < std::min(first + rows, elements.size()); ++i)
    {
        const auto& node = elements[i];
        const auto depth = node.parent.empty() ? std::size_t{0} : depths.at(node.parent) + 1;
        depths.emplace(node.id, depth);
        if (i >= first)
        {
            const float indent = static_cast<float>(std::min(depth, std::size_t{6})) * 9.f;
            const float y = bounds.y + 34.f + static_cast<float>(i - first) * 25.f;
            result.controls.push_back(
                {{bounds.x + 8.f + indent, y, bounds.width - 16.f - indent, 23},
                 node.id == session.selected() ? selected_color : button_color,
                 typed ? node.id + " [" +
                             std::array{"Overlay", "Visual", "Size box", "Horizontal", "Vertical",
                                        "Canvas", "Scroll", "Grid"}[node.panel.index()] +
                             "]"
                       : node.id,
                 {control_kind::select, node.id}});
            auto& row = result.controls.back();
            row.color_key = node.id == session.selected() ? "accent" : "control";
            if (!node.parent.empty())
            {
                row.source =
                    ui::drag_source_options{ui::drag_payload::text("atlas.editor.element", node.id),
                                            ui::drag_operations::move};
            }

            if (!std::holds_alternative<ui::leaf_layout>(node.panel))
            {
                row.destination =
                    ui::drop_target_options{{"atlas.editor.element"}, ui::drag_operations::move};
                row.accepts = [&session, id = node.id](const ui::drag_event& event)
                {
                    return session.can_reparent(event.payload.text(), id);
                };
            }
        }
    }

    const auto navigation = typed ? bounds.y + bounds.height - 26 : bounds.y + 336;
    if (first > 0)
    {
        button(result, {bounds.x + 8, navigation, 54, 24}, "Prev", control_kind::previous);
    }

    if (first / rows < last_page)
    {
        button(result, {bounds.x + 70, navigation, 54, 24}, "Next", control_kind::next);
    }
}

/// @brief Expose basic scalar authoring without binding to live preview entities.
void inspector(panel_plan& result, const document_session& session, ui::layout_rect bounds,
               bool authored, bool typed)
{
    const auto& elements = session.document().elements;
    const auto selected = std::ranges::find(elements, session.selected(), &ui_content::element::id);
    if (selected == elements.end())
    {
        throw std::logic_error("Editor inspector selection is unavailable");
    }

    const float x = bounds.x + 8;
    const float w = bounds.width - 16;
    result.controls.push_back({{x, bounds.y + 36, w, 26},
                               button_color,
                               selected->id + " (drop texture/material)",
                               {control_kind::drop_asset, selected->id}});
    result.controls.back().destination =
        ui::drop_target_options{{"atlas.asset"}, ui::drag_operations::copy};
    auto width = selected->requested.width_fixed
                     ? std::format("Width {:.0f}", selected->requested.width)
                     : std::string{"Width auto"};
    if (authored)
    {
        width += selected->requested.visible ? " | Visible" : " | Hidden";
    }

    result.controls.push_back({{x, bounds.y + 67, w, 26}, clear_color, std::move(width)});
    if (authored)
    {
        return;
    }

    button(result, {x, bounds.y + 99, (w - 4) / 2, 25}, "- Width", control_kind::narrower);
    button(result, {x + (w + 4) / 2, bounds.y + 99, (w - 4) / 2, 25}, "+ Width",
           control_kind::wider);
    button(result, {x, bounds.y + 132, w, 25}, selected->requested.visible ? "Visible" : "Hidden",
           control_kind::toggle_visible);
    if (!typed && !selected->generation &&
        !std::holds_alternative<ui::leaf_layout>(selected->panel))
    {
        button(result, {x, bounds.y + 167, w, 25}, "Add child", control_kind::add_child);
    }

    if (!selected->parent.empty())
    {
        button(result, {x, bounds.y + (typed ? 162.F : 200.F), w, 25}, "Remove subtree",
               control_kind::remove);
    }
}
} // namespace

/// @brief Keep the authored runtime viewport isolated between the editor panels.
panel_plan make_panels(const document_session& session, ui::layout_extent size, std::size_t page,
                       std::string_view status, const shell_areas* shell)
{
    panel_plan result;
    const float side = std::clamp(size.width * 0.23f, 132.f, 220.f);
    const float height = std::max(1.f, size.height - 64);
    const auto left = shell ? shell->hierarchy : ui::layout_rect{8, 48, side, height};
    const auto right =
        shell ? shell->inspector
              : ui::layout_rect{std::max(side + 24, size.width - side - 8), 48, side, height};
    const auto center =
        shell ? shell->preview
              : ui::layout_rect{side + 16, 48, std::max(1.f, right.x - side - 24), height};
    result.inspector = right;
    result.preview = {center.x, center.y + 32, center.width, std::max(1.f, center.height - 32)};
    if (!shell)
    {
        result.controls = {{left, panel_color, "Hierarchy"},
                           {right, panel_color, "Inspector"},
                           {center, panel_color, "Preview"}};
        button(result, {8, 8, 56, 30}, "New", control_kind::new_document);
        button(result, {70, 8, 58, 30}, "Save", control_kind::save);
        button(result, {134, 8, 72, 30}, "Reopen", control_kind::reopen);
        if (session.can_undo())
        {
            button(result, {212, 8, 62, 30}, "Undo", control_kind::undo);
        }

        if (session.can_redo())
        {
            button(result, {280, 8, 62, 30}, "Redo", control_kind::redo);
        }
    }

    const bool typed = shell && shell->native_controls;
    if (!typed)
    {
        result.controls.push_back(
            {{352, 8, std::max(1.f, size.width - 360), 30},
             clear_color,
             std::string{session.dirty() ? "Unsaved  " : "Saved  "} + std::string{status}});
    }

    if (!typed || (left.width >= 132 && left.height >= 85))
    {
        hierarchy(result, session, left, page, shell ? shell->rows : hierarchy_page_size, typed);
    }

    if (!typed || (right.width >= 148 && right.height >= 95))
    {
        const auto first = result.controls.size();
        inspector(result, session, right, shell && !typed, typed);
        if (typed)
        {
            auto first_control = result.controls.begin() + static_cast<std::ptrdiff_t>(first);
            result.controls.erase(std::remove_if(first_control, result.controls.end(),
                                                 [&](const auto& item)
                                                 {
                                                     return item.bounds.y + item.bounds.height >
                                                            right.y + right.height;
                                                 }),
                                  result.controls.end());
        }
    }

    return result;
}
} // namespace atlas::editor
