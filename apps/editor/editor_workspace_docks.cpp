/** @file @brief Adapt existing editor tools to the workspace dock regions. */
#include "editor_view_state.hpp"
#include <algorithm>

namespace atlas::editor
{
namespace
{
constexpr std::array<float, 4> surface{0.075F, 0.105F, 0.15F, 1}; ///< Opaque dock surface.
constexpr std::array<float, 4> clear{0, 0, 0, 0};                 ///< Text-only presentation.

/// @brief Keep collapsed regions out of the chrome tree.
void dock_header(panel_plan& plan, ui::layout_rect bounds, std::string title)
{
    if (bounds.width > 0 && bounds.height > 0)
    {
        plan.controls.push_back({bounds, surface, {}});
        plan.controls.push_back({{bounds.x, bounds.y, bounds.width, std::min(28.F, bounds.height)},
                                 clear,
                                 std::move(title)});
    }
}

/// @brief Show explanatory text only when the entire row fits the dock.
void dock_detail(panel_plan& plan, ui::layout_rect rect, float offset, std::string label)
{
    if (rect.width > 20 && rect.height >= offset + 24)
    {
        plan.controls.push_back(
            {{rect.x + 4, rect.y + offset, rect.width - 8, 24}, clear, std::move(label)});
    }
}
} // namespace

/// @brief Keep authoring tools and the document preview in distinct logical regions.
void editor_view::impl::compose_designer(panel_plan& plan)
{
    const auto& regions = workspace_geometry;
    const auto mode = workspace_shell->active;
    const auto index = static_cast<std::size_t>(mode);
    const bool accessibility = mode == workspace_mode::accessibility;
    auto& hierarchy_page = workspace_pages[index];
    const auto rows = static_cast<std::size_t>(std::clamp((regions.hierarchy.height - 60) / 25, 1.F,
                                                          static_cast<float>(hierarchy_page_size)));
    hierarchy_page = std::min(hierarchy_page, (session().document().elements.size() - 1) / rows);
    const shell_areas areas{regions.hierarchy, regions.inspector, regions.preview, true, rows};
    auto panels = make_panels(session(), {}, hierarchy_page, {}, &areas);
    panels.palette = plan.palette;
    if (panels.inspector.width >= 148 && panels.inspector.height >= 200)
    {
        if (accessibility)
        {
            workspace_accessibility_fields.append(panels, session(), true);
        }
        else
        {
            compose_inspectors(panels);
            if (project_palettes && !generation_fields.visible && !accessibility_fields.visible &&
                !theme_fields.visible)
            {
                project_palettes->append(panels);
            }
        }
    }

    dock_header(plan, regions.library, "Element Library");
    dock_header(plan, regions.hierarchy, "Hierarchy");
    dock_header(plan, regions.preview, accessibility ? "Accessibility preview" : "Design Preview");
    dock_header(plan, regions.inspector, "Inspector");
    dock_header(plan, regions.content, "Content Browser");
    dock_header(plan, regions.animations, "Animations");
    dock_detail(plan, regions.library, 28, "Layout");
    dock_detail(plan, regions.library, 52, "Canvas, Overlay, Grid");
    dock_detail(plan, regions.library, 76, "Horizontal, Vertical");
    dock_detail(plan, regions.library, 100, "Scroll, Size box");

    dock_detail(plan, regions.animations, 29, "Widget timeline (#102)");
    if (assets)
    {
        assets->append_dock(plan, regions.content);
    }
    else
    {
        dock_detail(plan, regions.content, 29, "Open a writable asset catalog to browse sources");
    }

    plan.preview = panels.preview;
    plan.inspector = panels.inspector;
    plan.controls.insert(plan.controls.end(), std::make_move_iterator(panels.controls.begin()),
                         std::make_move_iterator(panels.controls.end()));
    for (std::size_t dock = 0; dock < regions.splitters.size(); ++dock)
    {
        const auto& rect = regions.splitters[dock];
        if (rect.width > 0 && rect.height > 0)
        {
            plan.controls.push_back(
                {.bounds = rect,
                 .color = surface,
                 .label = dock_names[dock],
                 .action = {control_kind::workspace_shell, "drag:" + std::to_string(dock)},
                 .help = std::string{"Drag to resize "} + dock_names[dock],
                 .horizontal_splitter = dock == 0 || dock == 1 || dock == 4});
        }
    }
}
} // namespace atlas::editor
