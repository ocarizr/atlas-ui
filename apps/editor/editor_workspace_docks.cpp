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
        plan.stone_frames.push_back(bounds);
        plan.controls.push_back({bounds, surface, {}});
        plan.controls.push_back({{bounds.x, bounds.y, bounds.width, std::min(28.F, bounds.height)},
                                 clear,
                                 std::move(title)});
        plan.controls.back().heading = true;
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

/// @brief Reserve footer rows for inspector launchers before retaining the property controls.
void arrange_inspector_launchers(panel_plan& plan)
{
    const auto launcher = [](const control& item)
    {
        return item.action.target == "toggle" &&
               (item.action.kind == control_kind::accessibility ||
                item.action.kind == control_kind::theme ||
                item.action.kind == control_kind::generation ||
                item.action.kind == control_kind::project_palette);
    };
    const auto count = std::ranges::count_if(plan.controls, launcher);
    if (count == 0)
    {
        return;
    }

    const auto area = plan.inspector;
    const int columns = area.width >= 220.F ? 2 : 1;
    const auto rows = (count + columns - 1) / columns;
    const auto top = area.y + area.height - 6.F - static_cast<float>(rows) * 28.F;
    const auto column_width = (area.width - 16.F) / static_cast<float>(columns);
    int slot = 0;
    for (auto& item : plan.controls)
    {
        if (launcher(item))
        {
            const auto row = slot / columns;
            const auto column = slot % columns;
            item.bounds = {area.x + 8.F + static_cast<float>(column) * column_width,
                           top + static_cast<float>(row) * 28.F, column_width - 4.F, 24.F};
            if (columns == 2 && item.action.kind == control_kind::generation)
            {
                item.display_label = "Generation...";
            }

            if (columns == 2 && item.action.kind == control_kind::project_palette)
            {
                item.display_label = "Palettes...";
            }

            ++slot;
        }
    }

    std::erase_if(plan.controls,
                  [&](const auto& item)
                  {
                      const auto rect = item.bounds;
                      return !launcher(item) && rect.x >= area.x && rect.x < area.x + area.width &&
                             rect.y >= area.y && rect.y + rect.height > top;
                  });
}
} // namespace

/// @brief Keep authoring tools and the document preview in distinct logical regions.
void editor_view::impl::compose_designer(panel_plan& plan)
{
    const auto& regions = workspace_geometry;
    panel_plan panels;
    bool asset_inspector = false;
    {
        designer.observe(session());
        panels.inspector = regions.inspector;
        panels.preview = {regions.preview.x, regions.preview.y + 32, regions.preview.width,
                          std::max(1.F, regions.preview.height - 32)};
        designer.append_hierarchy(panels, regions.hierarchy, session());
        const auto resolved = layout.update(session().preview(), panels.preview);
        plan.preview_selection = session().preview_element(session().selected());
        if (assets && assets->append_material_inspector(panels, regions.inspector))
        {
            asset_inspector = true;
        }
        else if (view_models && view_models->settings)
        {
            view_models->append_widget_settings(panels, regions.inspector, session());
        }
        else
        {
            designer.append_inspector(panels, regions.inspector, session(),
                                      resolved.find(plan.preview_selection));
        }
    }

    panels.palette = plan.palette;
    bool inspector_has_header = asset_inspector;
    if (panels.inspector.width >= 148 && panels.inspector.height >= 200)
    {
        if (!asset_inspector && (!view_models || !view_models->settings) &&
            !designer.has_binding_picker())
        {
            compose_inspectors(panels);
            if (project_palettes && !generation_fields.visible && !accessibility_fields.visible &&
                !theme_fields.visible)
            {
                project_palettes->append(panels);
            }

            inspector_has_header = std::ranges::any_of(panels.controls,
                                                       [](const auto& item)
                                                       {
                                                           return item.action.target == "toggle" &&
                                                                  item.label.ends_with("| Back");
                                                       });
            if (!inspector_has_header)
            {
                arrange_inspector_launchers(panels);
            }
        }
    }

    compose_designer_docks(plan, panels, inspector_has_header);
}

/// @brief Add Designer dock chrome and transfer the preview and Inspector controls.
void editor_view::impl::compose_designer_docks(panel_plan& plan, panel_plan& panels,
                                               bool inspector_has_header)
{
    const auto& regions = workspace_geometry;
    dock_header(plan, regions.library, "Element Library");
    dock_header(plan, regions.hierarchy, "Hierarchy");
    if (view_models && regions.hierarchy.width >= 132.F && regions.hierarchy.height >= 110.F)
    {
        plan.controls.push_back({.bounds = {regions.hierarchy.x + 8.F, regions.hierarchy.y + 28.F,
                                            regions.hierarchy.width - 16.F, 24.F},
                                 .color = surface,
                                 .label = "Widget settings",
                                 .action = {control_kind::view_model, "widget-settings"},
                                 .selected = view_models->settings});
    }

    dock_header(plan, regions.preview, "Design Preview");
    dock_header(plan, regions.inspector, inspector_has_header ? "" : "Inspector");
    const bool models_docked = view_models && view_models->docked;
    if (!models_docked)
    {
        dock_header(plan, regions.content, "Content Browser");
    }

    dock_header(plan, regions.animations, "Animations | " + path().stem().string());
    designer.append_library(plan, regions.library, session(),
                            assets ? assets->catalog_records()
                                   : std::span<const atlas::assets::asset_record>{});
    animations.append(plan, regions.animations, session());

    if (models_docked)
    {
        view_models->append(plan, regions.content, session(), true);
    }
    else if (assets)
    {
        assets->append_dock(plan, regions.content);
    }
    else
    {
        dock_detail(plan, regions.content, 29, "Open a writable asset catalog to browse sources");
    }

    plan.preview = panels.preview;
    plan.inspector = panels.inspector;
    plan.inspector_preview = std::move(panels.inspector_preview);
    plan.inspector_pixels = std::move(panels.inspector_pixels);
    if (assets)
    {
        assets->append_document_images(plan, session());
    }

    plan.controls.insert(plan.controls.end(), std::make_move_iterator(panels.controls.begin()),
                         std::make_move_iterator(panels.controls.end()));
    compose_dock_splitters(plan);
}

/// @brief Use the same dock surfaces, resizing and typography as the Designer.
void editor_view::impl::compose_accessibility(panel_plan& plan)
{
    const auto& regions = workspace_geometry;
    auto& document = session();
    dock_header(plan, regions.hierarchy, "Semantic Tree");
    dock_header(plan, regions.preview, "Accessibility Preview");
    dock_header(plan, regions.inspector, "Semantic Inspector");
    dock_header(plan, regions.content,
                semantic_workspace.walking() ? "Focus Walkthrough" : "Findings");

    const auto inset = [](ui::layout_rect bounds, float top)
    {
        return ui::layout_rect{bounds.x + 6.F, bounds.y + top, std::max(0.F, bounds.width - 12.F),
                               std::max(0.F, bounds.height - top)};
    };
    plan.preview = inset(regions.preview, 59);
    plan.preview_selection = document.preview_element(document.selected());
    if (!semantic_workspace.capture(
            document, layout, plan.preview,
            [this](std::string_view key) -> std::optional<localization::resolved_text>
            {
                if (custom_accessible_text && accessible_text)
                {
                    auto text = accessible_text(key);
                    if (!text.empty())
                    {
                        return localization::resolved_text{std::move(text), {}};
                    }

                    return std::nullopt;
                }

                return translations ? translations->inspection_text(key) : std::nullopt;
            }))
    {
        semantic_workspace.clear();
        status = "Accessibility preview unavailable";
        return;
    }

    semantic_workspace.append_toolbar(plan, inset(regions.preview, 29));
    semantic_workspace.append_tree(plan, inset(regions.hierarchy, 29), document.selected());
    if (plan.preview.width > 0.F && plan.preview.height > 0.F)
    {
        const auto& preview = regions.preview;
        const ui::layout_rect annotation{preview.x + 171.F, preview.y + 2.F,
                                         std::max(0.F, preview.width - 177.F), 22.F};
        semantic_workspace.append_preview(plan, annotation, document);
    }

    plan.inspector = regions.inspector;
    if (plan.inspector.width >= 148.F)
    {
        semantic_workspace.append_inspector_tabs(plan, inset(plan.inspector, 29));
        const auto area = inset(plan.inspector, 54);
        if (semantic_workspace.editing() && area.height >= 145.F)
        {
            panel_plan fields;
            fields.inspector = area;
            workspace_accessibility_fields.append(fields, document, true);
            plan.controls.insert(plan.controls.end(),
                                 std::make_move_iterator(fields.controls.begin()),
                                 std::make_move_iterator(fields.controls.end()));
        }
        else if (!semantic_workspace.editing())
        {
            semantic_workspace.append_summary(plan, area, document);
        }
    }

    const auto bottom = inset(regions.content, 28);
    if (semantic_workspace.walking())
    {
        semantic_workspace.append_walkthrough(plan, bottom, document);
    }
    else
    {
        semantic_workspace.append_findings(plan, bottom);
    }

    if (assets)
    {
        assets->append_document_images(plan, document);
    }

    compose_dock_splitters(plan);
}

/// @brief Add keyboard-focusable resizing targets to the shared workspace geometry.
void editor_view::impl::compose_dock_splitters(panel_plan& plan)
{
    const auto& regions = workspace_geometry;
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
                 .horizontal_splitter = dock == 0 || dock == 1 || dock == 4,
                 .display_label = ""});
        }
    }
}
} // namespace atlas::editor
