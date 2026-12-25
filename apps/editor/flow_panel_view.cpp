/** @file @brief Region outline, graph canvas, contextual Inspector and Flow observations. */
#include "flow_panel.hpp"
#include <algorithm>
#include <set>

namespace atlas::editor
{
namespace
{
/// @brief Logical height of a row and its gap.
constexpr float row_height = 24;

/// @brief Append the shared editor section-heading style.
void heading(panel_plan& plan, ui::layout_rect area, std::string title)
{
    control label{area, {0, 0, 0, 0}, std::move(title)};
    label.heading = true;
    plan.controls.push_back(std::move(label));
}

/// @brief Fit the visible rows to the current panel geometry.
void place_page(std::vector<control>& rows, panel_plan& plan, ui::layout_rect area,
                std::size_t& page, std::string command)
{
    if (area.height < row_height || area.width <= 0)
    {
        return;
    }

    const auto capacity = static_cast<std::size_t>(area.height / row_height);
    const auto count = rows.size() > capacity && capacity > 1 ? capacity - 1 : capacity;
    const auto pages = std::max(std::size_t{1}, (rows.size() + count - 1) / count);
    page %= pages;
    for (std::size_t i = 0; i < count && page * count + i < rows.size(); ++i)
    {
        auto& row = rows[page * count + i];
        row.bounds = {area.x, area.y + static_cast<float>(i) * row_height, area.width, 22};
        plan.controls.push_back(std::move(row));
    }

    if (pages > 1 && capacity > 1)
    {
        plan.controls.push_back(
            {{area.x, area.y + static_cast<float>(count) * row_height, area.width, 22},
             {0.14F, 0.21F, 0.30F, 1},
             "Page " + std::to_string(page + 1) + "/" + std::to_string(pages) + "  >",
             {control_kind::flow, std::move(command)}});
    }
}
} // namespace

/// @brief Show roots and descend through each owning screen.
void flow_panel::append_outline(panel_plan& plan, ui::layout_rect area)
{
    const auto& graph = document_.edit().current().graph;
    std::vector<control> rows;
    std::set<std::string_view> visited;
    const auto selection = tool_.selection();
    const auto append = [&](const auto& self, const ui_content::flow_region& region,
                            std::size_t depth) -> void
    {
        if (!visited.insert(region.id).second)
        {
            return;
        }

        const auto indent = std::string(std::min(depth, std::size_t{6}) * 2, ' ');
        button(rows, indent + region.id, "region:" + region.id);
        rows.back().selected =
            std::ranges::find(selection, editor_flow::item_ref{editor_flow::item_kind::region,
                                                               region.id}) != selection.end();
        for (const auto& screen : graph.screens)
        {
            if (screen.region != region.id)
            {
                continue;
            }

            const editor_flow::item_ref item{editor_flow::item_kind::screen, screen.id};
            button(rows,
                   indent + (region.initial == screen.id ? "  > " : "    ") + tool_.caption(item),
                   "screen:" + screen.id);
            rows.back().selected = std::ranges::find(selection, item) != selection.end();
            for (const auto& child : graph.regions)
            {
                if (child.owner == screen.id)
                {
                    self(self, child, depth + 2);
                }
            }
        }
    };
    for (const auto& region : graph.regions)
    {
        if (region.owner.empty())
        {
            append(append, region, 0);
        }
    }

    for (const auto& region : graph.regions)
    {
        append(append, region, 0);
    }

    for (const auto& screen : graph.screens)
    {
        if (std::ranges::find(graph.regions, screen.region, &ui_content::flow_region::id) ==
            graph.regions.end())
        {
            button(rows,
                   tool_.caption({editor_flow::item_kind::screen, screen.id}) +
                       "  [missing region]",
                   "screen:" + screen.id);
        }
    }

    place_page(rows, plan, area, outline_page_, "outline-page");
}

/// @brief Keep the collapsed state and the last failure or preview result visible.
void flow_panel::append_diagnostics(panel_plan& plan, ui::layout_rect area)
{
    plan.controls.push_back({{area.x, area.y, 135, 22},
                             {0.14F, 0.21F, 0.30F, 1},
                             diagnostics_open_ ? "Diagnostics  v" : "Diagnostics  >",
                             {control_kind::flow, "diagnostics"}});
    const auto draft = document_.edit().dirty() ? "Draft has unsaved changes" : "Draft saved";
    const auto runtime = !preview_              ? "Preview unavailable"
                         : preview_->applying() ? "Validating draft"
                         : preview_->running()  ? "Running snapshot"
                                                : "Preview stopped";
    plan.controls.push_back({{area.x + 143, area.y, std::max(0.F, area.width - 143), 22},
                             {0, 0, 0, 0},
                             std::string{draft} + "   |   " + runtime});
    if (diagnostics_open_)
    {
        auto detail = status_;
        if (detail.empty() && preview_)
        {
            detail = preview_->diagnostic();
        }

        if (detail.empty())
        {
            detail = "Drag an output socket onto a screen. Right-click to add a node.";
        }

        control message{{area.x, area.y + 25, area.width, std::max(0.F, area.height - 25)},
                        {0.12F, 0.20F, 0.29F, 1},
                        std::move(detail)};
        message.wrap = true;
        plan.controls.push_back(std::move(message));
    }
}

/// @brief Compose graph commands and explicit preview entry choices.
void flow_panel::append_toolbar(panel_plan& plan, bool show_history,
                                std::span<const editor_flow::item_ref> selection)
{
    const auto bounds = plan.preview;
    const std::array actions{"screen", "region", "delete",        "fit",
                             "zoom-",  "zoom+",  "preview:apply", "preview:apply-selected",
                             "save",   "undo",   "redo",          "recover",
                             "discard"};
    const std::array titles{"Add node", "Add region",  "Delete",         "Fit graph", "Zoom -",
                            "Zoom +",   "Apply entry", "Apply selected", "Save Flow", "Undo",
                            "Redo",     "Recover",     "Discard"};
    constexpr std::size_t columns = 8;
    const auto width = std::max(1.F, (bounds.width - 8) / static_cast<float>(columns) - 4);
    for (std::size_t i = 0; i < actions.size(); ++i)
    {
        const auto action = std::string_view{actions[i]};
        if ((!show_history && i >= 8 && i <= 10) || (i >= 11 && !document_.recovery_pending()))
        {
            continue;
        }

        const auto row = i / columns;
        plan.controls.push_back({{bounds.x + 4 + static_cast<float>(i % columns) * (width + 4),
                                  bounds.y + static_cast<float>(row) * 26, width, 23},
                                 {0.14F, 0.21F, 0.30F, 1},
                                 titles[i],
                                 {control_kind::flow, actions[i]}});
        const bool selected_screen =
            selection.size() == 1 && selection.front().kind == editor_flow::item_kind::screen;
        plan.controls.back().enabled =
            (action != "delete" || !selection.empty()) &&
            (action != "preview:apply" || preview_ != nullptr) &&
            (action != "preview:apply-selected" || (preview_ && selected_screen));
    }
}

/// @brief Place the graph, contextual side panels and observations within the workspace.
void flow_panel::append(panel_plan& plan, ui::layout_engine& layout, ui::paint_engine& paint,
                        const document_session& ui, bool show_history)
{
    if (preview_visible_)
    {
        append_preview(plan);
        return;
    }

    const auto selection = tool_.selection();
    if (inspected_ != selection)
    {
        inspected_ = selection;
        page_ = 0;
        editing_.clear();
        asset_open_ = operation_open_ = false;
        asset_query_.clear();
    }

    const auto bounds = plan.preview;
    const auto outline = std::clamp(bounds.width * 0.18F, 88.F, 166.F);
    const auto inspector = std::clamp(bounds.width * 0.27F, 118.F, 290.F);
    const auto diagnostics = diagnostics_open_ ? 78.F : 26.F;
    const auto height = std::max(1.F, bounds.height - 54 - diagnostics - 4);
    graph_bounds_ = {bounds.x + outline + 8, bounds.y + 54,
                     std::max(1.F, bounds.width - outline - inspector - 16), height};

    editor_flow::canvas_colors colors;
    if (plan.palette)
    {
        const auto swatch = [&](std::string_view key, ui::rgba& color)
        {
            const auto slot = plan.palette->try_find(key);
            const auto* value = slot ? plan.palette->try_color(*slot) : nullptr;
            if (value)
            {
                color = *value;
            }
        };
        swatch("background", colors.background);
        swatch("control", colors.surface);
        swatch("accent", colors.accent);
        swatch("muted_text", colors.muted);
    }

    plan.tool = canvas_.arrange(graph_bounds_, layout, paint, colors);
    for (const auto& item : canvas_.labels())
    {
        if (item.bounds.width > 18 && item.bounds.height >= 16)
        {
            plan.controls.push_back({item.bounds, {0, 0, 0, 0}, item.text});
        }
    }

    append_toolbar(plan, show_history, selection);

    const auto side_y = graph_bounds_.y;
    const auto right = graph_bounds_.x + graph_bounds_.width + 4;
    heading(plan, {bounds.x + 4, side_y, outline - 4, 22}, "Regions");
    heading(plan, {right, side_y, inspector, 22}, "Inspector");
    append_outline(plan, {bounds.x + 4, side_y + 25, outline - 4, height - 25});
    fields_.clear();
    std::vector<control> rows;
    inspect(rows, ui);
    if (!editing_.empty())
    {
        rows.insert(rows.begin(), {{}, {0, 0, 0, 0}, "Enter to apply   Esc to cancel"});
    }

    place_page(rows, plan, {right, side_y + 25, inspector, height - 25}, page_, "page");

    append_diagnostics(plan, {bounds.x + 4, side_y + height + 4, bounds.width - 8, diagnostics});
    if (preview_ && (preview_->applying() || preview_->running()))
    {
        const auto diagnostics_y = side_y + height + 4;
        plan.controls.push_back({{bounds.x + bounds.width - 128, diagnostics_y, 124, 22},
                                 {0.14F, 0.21F, 0.30F, 1},
                                 "Show preview",
                                 {control_kind::flow, "preview:show"}});
    }

    if (context_at_)
    {
        const auto width_menu = std::min(150.F, graph_bounds_.width);
        context_bounds_ = {std::clamp(static_cast<float>(context_at_->x), graph_bounds_.x,
                                      graph_bounds_.x + graph_bounds_.width - width_menu),
                           std::clamp(static_cast<float>(context_at_->y), graph_bounds_.y,
                                      graph_bounds_.y + std::max(0.F, graph_bounds_.height - 25)),
                           width_menu, 25};
        plan.controls.push_back({context_bounds_,
                                 {0.14F, 0.21F, 0.30F, 1},
                                 "Add node here",
                                 {control_kind::flow, "context-screen"}});
        plan.stone_frames.push_back(context_bounds_);
    }
}
} // namespace atlas::editor
