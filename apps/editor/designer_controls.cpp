/** @file @brief Compose the element library and hierarchy controls in their dock bounds. */
#include "designer_authoring.hpp"
#include "designer_hierarchy.hpp"
#include "editor_text_field.hpp"
#include <algorithm>
#include <utility>

namespace atlas::editor
{
namespace
{
/// @brief Fallback chrome button color.
constexpr std::array<float, 4> background{0.14F, 0.21F, 0.30F, 1};

/// @brief Create a control with an owner-local Designer command.
control& command(panel_plan& plan, ui::layout_rect bounds, std::string label, std::string target)
{
    return plan.controls.emplace_back(bounds, background, std::move(label),
                                      control_action{control_kind::designer, std::move(target)});
}
} // namespace

/// @brief Arrange built-in choices as commands and drag sources.
void designer_authoring::append_library(panel_plan& plan, ui::layout_rect bounds,
                                        const document_session& session,
                                        std::span<const assets::asset_record> records)
{
    if (bounds.width < 132 || bounds.height < 60)
    {
        return;
    }

    const auto tab_width = (bounds.width - 20) / 2;
    auto& builtins = command(plan, {bounds.x + 8, bounds.y + 28, tab_width, 23},
                             "Built-in elements", "library-builtins");
    builtins.display_label = "Built-in";
    builtins.color_key = project_widgets_ ? "control" : "accent";
    auto& widgets = command(plan, {bounds.x + 12 + tab_width, bounds.y + 28, tab_width, 23},
                            "Project widgets", "library-widgets");
    widgets.display_label = "Widgets";
    widgets.color_key = project_widgets_ ? "accent" : "control";
    const ui::layout_rect choices{bounds.x, bounds.y + 54, bounds.width, bounds.height - 54};
    if (project_widgets_ && !wrap_)
    {
        append_widget_library(plan, choices, session, records);
        return;
    }

    const auto reason = wrap_ ? std::string{} : session.insertion_rejection(session.selected());
    const auto width = tab_width;
    const auto all_rows = element_type_names.size() / 2;
    const auto visible = static_cast<std::size_t>(std::max(0.F, choices.height / 27.F));
    if (visible == 0)
    {
        return;
    }

    const auto rows = visible >= all_rows ? all_rows : std::max(std::size_t{1}, visible - 1);
    builtin_page_ %= (all_rows - 1) / rows + 1;
    const auto first = builtin_page_ * rows * 2;
    const auto end = std::min(element_type_names.size(), first + rows * 2);
    for (auto i = first; i < end; ++i)
    {
        const auto row = (i - first) / 2;
        const auto y = choices.y + static_cast<float>(row) * 27;

        const auto type = std::string{element_type_names[i]};
        auto& item =
            command(plan, {bounds.x + 8 + static_cast<float>(i % 2) * (width + 4), y, width, 24},
                    (wrap_ ? "Wrap with " : "Add ") + type, "type:" + type);
        item.help = reason;
        item.display_label = element_type_names[i];
        item.enabled = !wrap_ || i != static_cast<std::size_t>(element_type::visual);
        if (!wrap_)
        {
            item.source = ui::drag_source_options{
                ui::drag_payload::text(designer_hierarchy::builtin_payload, type),
                ui::drag_operations::copy};
        }
    }

    if (rows < all_rows && visible > 1)
    {
        const auto y = choices.y + static_cast<float>(rows) * 27;
        command(plan, {bounds.x + 8, y, width, 23}, "More built-in types", "builtin-next")
            .display_label = "More types";
    }
}

/// @brief Present the current window onto the expanded or filtered hierarchy.
void designer_authoring::append_hierarchy(panel_plan& plan, ui::layout_rect bounds,
                                          const document_session& session)
{
    if (bounds.width < 132 || bounds.height < 110)
    {
        return;
    }

    auto& search = command(plan, {bounds.x + 8, bounds.y + 54, bounds.width - 16, 24},
                           "Search hierarchy", "search");
    search.label += editing_ == "search" ? " | " + editor_field_caption(draft_)
                    : search_.empty()    ? ""
                                         : " | " + search_;
    const auto visible =
        designer_hierarchy::hierarchy_rows(session.document(), collapsed_, search_);

    rows_ = static_cast<std::size_t>(std::max(1.F, (bounds.height - 106) / 26));
    offset_ = std::min(offset_, visible.size() - std::min(rows_, visible.size()));
    for (std::size_t i = offset_; i < std::min(visible.size(), offset_ + rows_); ++i)
    {
        const auto [node, depth, has_children] = visible[i];
        const auto y = bounds.y + 80 + static_cast<float>(i - offset_) * 26;
        const auto x = bounds.x + 8 + static_cast<float>(std::min(depth, std::size_t{5})) * 8;
        const auto width = bounds.x + bounds.width - 8 - x;
        if (has_children)
        {
            const bool closed = collapsed_.contains(node->id);
            auto& toggle =
                command(plan, {x, y + 1, 21, 22}, (closed ? "Expand " : "Collapse ") + node->id,
                        "toggle:" + node->id);
            toggle.display_label = closed ? "+" : "-";
        }

        auto& entry = plan.controls.emplace_back(ui::layout_rect{x + 24, y + 2, width - 44, 21},
                                                 background, designer_hierarchy::row_label(*node),
                                                 control_action{control_kind::select, node->id});
        entry.color_key = node->id == session.selected() ||
                                  std::ranges::find(selected_ids_, node->id) != selected_ids_.end()
                              ? "accent"
                              : "control";
        configure_drop(entry, session);
        if (!node->parent.empty())
        {
            entry.source = ui::drag_source_options{
                ui::drag_payload::text(designer_hierarchy::element_payload, node->id),
                ui::drag_operations::move};
            for (const auto direction : {-1.F, 1.F})
            {
                auto& target = plan.controls.emplace_back(
                    ui::layout_rect{x + width - 19, y + (direction > 0 ? 13.F : 1.F), 19, 11},
                    background, (direction < 0 ? "Move before " : "Move after ") + node->id,
                    control_action{control_kind::designer_drop, node->id, direction});
                target.display_label = direction < 0 ? "^" : "v";
                configure_drop(target, session);
            }
        }
    }

    const auto footer = bounds.y + bounds.height - 25;
    const auto width = (bounds.width - 24) / 4;
    command(plan, {bounds.x + 8, footer, width, 23}, "Scroll hierarchy up", "up").display_label =
        "Up";
    command(plan, {bounds.x + 10 + width, footer, width, 23}, "Scroll hierarchy down", "down")
        .display_label = "Down";
    command(plan, {bounds.x + 12 + width * 2, footer, width, 23},
            moving_.empty() ? "Move selection" : "Cancel move", "move")
        .display_label = moving_.empty() ? "Move" : "Cancel";
    command(plan, {bounds.x + 14 + width * 3, footer, width, 23},
            multi_select_ ? "End multi-select" : "Multi-select", "multi")
        .display_label = multi_select_ ? "Done" : "Multi";
}
} // namespace atlas::editor
