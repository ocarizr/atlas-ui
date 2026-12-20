/** @file @brief Compose the opt-in task ribbon, direct workspace choices and document tabs. */
#include "editor_view_state.hpp"
#include <algorithm>

namespace atlas::editor
{
namespace
{
constexpr std::array<float, 4> surface{0.075F, 0.105F, 0.15F, 1}; ///< Opaque chrome surface.
constexpr std::array<float, 4> button{0.14F, 0.21F, 0.30F, 1};    ///< Interactive rectangle.
constexpr std::array<float, 4> clear{0, 0, 0, 0};                 ///< Text-only rectangle.

constexpr auto shell_command = control_kind::workspace_shell; ///< Workspace-owned route.

/// @brief Convert the filename through the platform's UTF-8 path representation.
std::string filename(const std::filesystem::path& path)
{
    const auto utf8 = path.filename().u8string();
    return {utf8.begin(), utf8.end()};
}

/// @brief Position controls in reading order and wrap before the viewport edge.
class ribbon_row
{
  public:
    /// @brief Start an independent strip at the requested logical height.
    ribbon_row(panel_plan& plan, ui::layout_rect strip)
        : plan_{plan}, right_{strip.width - 8}, y_{strip.y}
    {
    }

    /// @brief Append a passive label or an owned command in navigation order.
    void add(float width, std::string caption, control_kind kind = control_kind::none,
             std::string target = {}, bool enabled = true, bool selected = false,
             std::string help = {}, accessibility::role role = accessibility::role::button,
             std::string_view icon = {}, std::optional<std::string_view> display_label = {})
    {
        width = std::min(width, std::max(1.F, right_ - 8));
        if (x_ > 8 && x_ + width > right_)
        {
            x_ = 8;
            y_ += 28;
        }

        plan_.controls.push_back({.bounds = {x_, y_, width, 24},
                                  .color = kind == control_kind::none ? clear : button,
                                  .label = std::move(caption),
                                  .action = {kind, std::move(target)},
                                  .color_key = selected ? "accent" : "",
                                  .help = std::move(help),
                                  .role = role,
                                  .enabled = enabled,
                                  .selected = selected,
                                  .icon = icon,
                                  .display_label = display_label});
        x_ += width + 4;
    }

    /// @brief Place a heading above its commands and separate neighboring command groups.
    void group(std::string heading, float width)
    {
        if (grouped_ && x_ + 10 + width > right_)
        {
            x_ = 8;
            y_ += 50;
        }

        if (x_ > 8)
        {
            plan_.controls.push_back({.bounds = {x_, y_ - 18, 1, 40},
                                      .color = surface,
                                      .label = {},
                                      .color_key = "stone_edge"});
            x_ += 10;
        }

        if (!grouped_)
        {
            y_ += 20;
        }

        grouped_ = true;
        plan_.controls.push_back(
            {.bounds = {x_, y_ - 22, std::max(1.F, std::min(width, right_ - x_)), 22},
             .color = clear,
             .label = std::move(heading),
             .heading = true});
    }

    /// @brief Logical top of the next strip.
    [[nodiscard]] float end() const noexcept
    {
        return y_ + 28;
    }

  private:
    bool grouped_ = false; ///< Heading space reserved above grouped commands.
    panel_plan& plan_;     ///< Output in visual and keyboard order.
    float right_;          ///< Right edge after the gutter.
    float y_;              ///< Current wrapped row.
    float x_ = 8;          ///< Next control's left edge.
};

/// @brief Draw only visible surfaces.
void background(panel_plan& plan, ui::layout_rect rect, std::string title = {})
{
    if (rect.width > 0 && rect.height > 0)
    {
        plan.controls.push_back({rect, surface, std::move(title)});
    }
}

/// @brief Compose workspace-specific ribbon groups above the document strip.
void ribbon_commands(ribbon_row& row, const workspace_preferences& state, bool can_close,
                     bool recovery_pending, bool has_flow, bool sizing_open,
                     const project_actions& projects, const project_build_state& build,
                     bool has_documents, bool code_project, bool widget_script,
                     bool can_create_script)
{
    switch (state.ribbon)
    {
        case 0:
            row.group("Widget documents", 420);
            row.add(126, "New Document", control_kind::new_document, {}, true, false,
                    "Create a widget document", accessibility::role::button, "+");
            row.add(150, "Open Document", shell_command, "document-open", has_documents, false,
                    "Open a widget XML document", accessibility::role::button, "\U0001F5C1");
            row.add(64, "Reopen", control_kind::reopen);
            row.add(54, "Close", control_kind::close_document, {}, can_close);
            row.group("Recovery", 92);
            row.add(92, "Recover Draft", control_kind::recover_document, {}, recovery_pending);
            break;
        case 4:
            row.group("Project files", 523);
            row.add(117, "New Project", shell_command, "project-new", bool(projects.create), false,
                    "Create a project folder", accessibility::role::button, "+");
            row.add(122, "Open Project", shell_command, "project-open", bool(projects.open), false,
                    "Open an Atlas project", accessibility::role::button, "\U0001F5C1");
            row.add(119, "Save Project", shell_command, "project-save", bool(projects.save), false,
                    "Save project documents and flow", accessibility::role::button, "\U0001F4BE");
            row.add(136, "Project Settings", shell_command, "project-settings",
                    bool(projects.settings.load) && !build.pending.valid(), false,
                    "Configure the project");
            row.group("Build Tools", 402);
            row.add(112, "Cook Project", shell_command, "project-cook",
                    bool(projects.cook) && !build.pending.valid(), false,
                    "Prepare content for the project's startup Flow");
            row.add(143, "Incremental Cook", shell_command, "project-incremental",
                    bool(projects.cook) && !build.pending.valid(), build.incremental,
                    "Reuse compatible prepared assets from the previous cook",
                    accessibility::role::checkbox, {},
                    build.incremental ? "[x] Incremental Cook" : "[ ] Incremental Cook");
            row.add(131, "Package Project", shell_command, "project-package",
                    bool(projects.package) && !build.pending.valid(), false,
                    "Assemble a Windows distribution using saved project settings");
            row.group("Development", 148);
            row.add(148, "Open in VS Code", control_kind::assets_content, "open-project-code",
                    code_project, false, "Open the project's generated VS Code workspace");
            break;
        case 1:
            row.add(55, "Source");
            row.add(165, widget_script ? "Open widget script" : "Create widget script",
                    control_kind::assets_content,
                    widget_script ? "open-widget-code" : "widget-script/begin",
                    widget_script ? code_project : can_create_script, false,
                    widget_script ? "Open the current widget's Lua source"
                                  : "Create Lua for a ViewModel context in this widget",
                    accessibility::role::button, "</>");
            break;
        case 2:
            for (std::size_t index = 0; index < workspace_names.size(); ++index)
            {
                row.add(110, workspace_names[index], shell_command, "mode:" + std::to_string(index),
                        index != 1 || has_flow, static_cast<std::size_t>(state.active) == index);
            }

            break;
        case 3:
        {
            const auto& layout = state.docks[static_cast<std::size_t>(state.active)];
            row.add(60, "Panels");
            for (std::size_t index = 0; index < dock_names.size(); ++index)
            {
                const auto dock = static_cast<workspace_dock>(index);
                row.add(154,
                        std::string{layout.collapsed(dock) ? "Show " : "Hide "} + dock_names[index],
                        shell_command, "toggle:" + std::to_string(index));
            }

            row.add(154,
                    layout.collapsed(workspace_dock::animations) ? "Show Animations"
                                                                 : "Hide Animations",
                    shell_command, "toggle:" + std::to_string(dock_names.size()));
            row.add(60, "Layout");
            row.add(154, "Restore default layout", shell_command, "reset");
            row.add(114, "Save Layout As", shell_command, "layout-save");
            row.add(112, "Load Layout", shell_command, "layout-load", true, false, {},
                    accessibility::role::button, "\u25BE");
            row.add(105, sizing_open ? "Hide sizing" : "Resize docks", shell_command,
                    "dock-sizing");
            if (sizing_open)
            {
                for (std::size_t index = 0; index < dock_names.size(); ++index)
                {
                    row.add(117, dock_names[index]);
                    row.add(27, "-", shell_command, "narrow:" + std::to_string(index), true, false,
                            std::string{"Shrink "} + dock_names[index]);
                    row.add(27, "+", shell_command, "widen:" + std::to_string(index), true, false,
                            std::string{"Grow "} + dock_names[index]);
                }
            }

            break;
        }
        default:
            throw std::logic_error("Unknown ribbon group");
    }
}

/// @brief Offer the staged filename and model without growing the workspace layout owner.
void append_widget_script_prompt(ribbon_row& row, const widget_script_prompt& prompt,
                                 std::span<const ui_content::model_context> models)
{
    if (models.empty())
    {
        return;
    }

    row.add(242, "script/" + prompt.destination);
    row.add(152, "Model: " + models[prompt.context % models.size()].name,
            control_kind::assets_content, "widget-script/context");
    row.add(72, "Create", control_kind::assets_content, "widget-script/confirm");
    row.add(72, "Cancel", control_kind::assets_content, "widget-script/cancel");
}

/// @brief Show the available tabs and keep the collapse control beside them.
void ribbon_tabs(ribbon_row& tabs, const workspace_preferences& state)
{
    // Persisted tab IDs stay independent of presentation order.
    for (const std::size_t tab : std::array<std::size_t, 5>{0, 4, 1, 2, 3})
    {
        if (state.ribbon_available(tab))
        {
            tabs.add(92, ribbon_names[tab], shell_command, "ribbon:" + std::to_string(tab), true,
                     tab == state.ribbon && !state.ribbon_collapsed, {}, accessibility::role::tab);
        }
    }

    tabs.add(112, state.ribbon_collapsed ? "Expand ribbon" : "Collapse ribbon", shell_command,
             "ribbon-collapse");
}
} // namespace

/// @brief Keep open document owners discoverable as the strip wraps or pages.
float editor_view::impl::compose_document_tabs(panel_plan& plan, ui::layout_rect strip,
                                               const std::string& owner, bool viewing_flow)
{
    ribbon_row documents{plan, strip};
    if (!workspace)
    {
        documents.add(138, owner + (session().dirty() ? " *" : ""));
        return documents.end();
    }

    const auto open = workspace->tabs();
    const auto capacity = static_cast<std::size_t>(std::clamp((strip.width - 177) / 142, 1.F, 8.F));
    const auto pages = (open.size() + capacity - 1) / capacity;
    if (tab_owner != workspace->active_id())
    {
        tab_owner = workspace->active_id();
        const auto active = std::ranges::find(open, tab_owner, &document_tab::id);
        document_page = static_cast<std::size_t>(active - open.begin()) / capacity;
    }

    document_page = std::min(document_page, pages - 1);
    if (viewing_flow && flow)
    {
        documents.add(138, owner + (flow->history().dirty() ? " *" : ""), shell_command, "mode:1",
                      true, true, "Flow document", accessibility::role::tab);
    }

    if (pages > 1)
    {
        documents.add(53, "Previous tabs", shell_command, "tabs-previous", document_page > 0);
    }

    for (auto tab = document_page * capacity;
         tab < std::min(open.size(), (document_page + 1) * capacity); ++tab)
    {
        const auto& item = open[tab];
        const auto utf8 = item.path.u8string();
        documents.add(138, filename(item.path) + (item.dirty ? " *" : ""),
                      control_kind::document_tab, std::to_string(item.id), true,
                      !viewing_flow && item.id == workspace->active_id(),
                      {utf8.begin(), utf8.end()}, accessibility::role::tab);
    }

    if (pages > 1)
    {
        documents.add(53, "Next tabs", shell_command, "tabs-next", document_page + 1 < pages);
    }

    return documents.end();
}

/// @brief Compose the window identity, document history and playback controls.
float editor_view::impl::compose_workspace_identity(panel_plan& plan, float width,
                                                    const std::string& owner,
                                                    const char* workspace_name, bool viewing_flow)
{
    const auto document = workspace ? std::to_string(workspace->active_id()) : std::string{"0"};
    const auto history_target = viewing_flow ? "flow" : document;

    ribbon_row identity{plan, {.y = 6, .width = width}};
    identity.add(184, std::string{"Atlas UI  |  "} + workspace_name);
    identity.add(178, owner);
    using enum accessibility::role;
    if (active_workspace_preferences().active == workspace_mode::localization && translations)
    {
        const auto command = control_kind::localization;
        identity.add(66, "Save " + owner, command, "save", translations->can_save(), false, owner,
                     button, "\u2193", "Save");
        identity.add(66, "Undo " + owner, command, "undo", translations->can_undo(), false, owner,
                     button, "\u21B6", "Undo");
        identity.add(66, "Redo " + owner, command, "redo", translations->can_redo(), false, owner,
                     button, "\u21B7", "Redo");
        return identity.end();
    }

    identity.add(66, "Save " + owner, control_kind::save, history_target, true, false, owner,
                 button, "\u2193", "Save");
    identity.add(66, "Undo " + owner, control_kind::undo, history_target,
                 viewing_flow ? flow->history().can_undo() : session().can_undo(), false, owner,
                 button, "\u21B6", "Undo");
    identity.add(66, "Redo " + owner, control_kind::redo, history_target,
                 viewing_flow ? flow->history().can_redo() : session().can_redo(), false, owner,
                 button, "\u21B7", "Redo");
    identity.add(77, viewing_flow && flow->showing_preview() ? "Preview" : "Editing");
    constexpr std::array playback{"Play", "Pause", "Step", "Stop"};
    constexpr std::array glyphs{"\u25B6", "\u2016", "\u25B8", "\u25A0"};
    for (std::size_t command = 0; command < playback.size(); ++command)
    {
        if (viewing_flow && command == 0)
        {
            identity.add(65, playback[command], control_kind::flow, "preview:play",
                         flow->has_preview(), false, "Start Flow from its authored entry", button,
                         glyphs[command]);
            continue;
        }

        if (viewing_flow && command == 3)
        {
            identity.add(65, playback[command], control_kind::flow, "preview:stop-ribbon",
                         flow->preview_active(), false, "Stop the current Flow snapshot", button,
                         glyphs[command]);
            continue;
        }

        identity.add(65, playback[command], control_kind::unavailable, {}, false, false,
                     "Requires the isolated Play in Editor owner (#91)", button, glyphs[command]);
    }

    return identity.end();
}

/// @brief Share a status row with the standalone and docked workspace layouts.
void editor_view::impl::compose_workspace_status(panel_plan& plan, ui::layout_rect bounds, float y,
                                                 const std::string& owner,
                                                 const char* workspace_name)
{
    if (bounds.height >= y + 29)
    {
        ribbon_row footer{plan, {.y = bounds.height - 26, .width = bounds.width}};
        const auto width = std::max(1.F, bounds.width - 16);
        if (status.empty())
        {
            footer.add(width, owner + "  |  " + workspace_name);
        }
        else
        {
            footer.add(width, status, control_kind::none, {}, true, false, {},
                       accessibility::role::text);
        }
    }
}

/// @brief Compose the three authoring panes above references and the fitted widget preview.
void editor_view::impl::compose_view_model_workspace(panel_plan& plan, ui::layout_rect area)
{
    if (area.height >= 350.F && area.width >= 600.F)
    {
        const auto footer_height = std::min(area.height * 0.26F, 180.F);
        auto schema = area;
        schema.height -= footer_height + 4.F;
        view_models->append(plan, schema, session());
        const auto preview_width = area.width * 0.40F;
        const auto split = area.x + area.width - preview_width;
        const auto top = schema.y + schema.height + 4.F;
        const ui::layout_rect preview{split, top, preview_width, footer_height};
        background(plan, preview);
        plan.stone_frames.push_back(preview);
        plan.controls.push_back(
            {{split + 6.F, top + 4.F, preview_width - 12.F, 22.F}, clear, "Design Preview"});
        plan.controls.back().heading = true;
        plan.controls.back().role = accessibility::role::text;
        plan.preview = {split + 6.F, top + 28.F, preview_width - 12.F, footer_height - 34.F};
        const auto& root = session().document().elements.front().requested;
        plan.fitted_preview =
            ui::layout_extent{root.width_fixed && root.width > 0.F ? root.width : 360.F,
                              root.height_fixed && root.height > 0.F ? root.height : 240.F};
        const ui::layout_rect references{area.x, top, split - area.x - 4.F, footer_height};
        view_models->append_reference_summary(plan, references, session());
    }
    else
    {
        plan.tool = ui::paint_snapshot{};
        view_models->append(plan, area, session());
    }
}

/// @brief Make room for the docked schema without modifying the saved workspace layout.
void editor_view::impl::arrange_workspace_docks(ui::layout_rect area)
{
    const auto& state = active_workspace_preferences();
    auto docks = state.docks[static_cast<std::size_t>(state.active)];
    if (state.active == workspace_mode::accessibility)
    {
        for (auto unused : {workspace_dock::library, workspace_dock::animations})
        {
            if (!docks.collapsed(unused))
            {
                docks.toggle(unused);
            }
        }
    }

    if (state.active == workspace_mode::designer && view_models && view_models->docked)
    {
        for (auto dock : {workspace_dock::animations, workspace_dock::library})
        {
            if (!docks.collapsed(dock))
            {
                docks.toggle(dock);
            }
        }

        docks.fractions[2] = std::max(docks.fractions[2], std::min(0.60F, 210.F / area.height));
    }

    if (state.active == workspace_mode::designer && animations.maximized(session()) &&
        !docks.collapsed(workspace_dock::animations) && !docks.collapsed(workspace_dock::bottom))
    {
        if (!docks.collapsed(workspace_dock::content))
        {
            docks.toggle(workspace_dock::content);
        }

        docks.fractions[2] = 0.62F;
    }

    workspace_geometry = arrange_workspace(area, docks);
}

/// @brief Compose the active ribbon commands and the widget Lua confirmation row.
float editor_view::impl::compose_workspace_groups(panel_plan& plan, ui::layout_rect bounds, float y,
                                                  bool viewing_flow)
{
    const auto& state = active_workspace_preferences();
    ribbon_row groups{plan, {.y = y, .width = bounds.width}};
    ribbon_commands(groups, state, workspace && workspace->size() > 1,
                    workspace && workspace->recovery_pending(), flow != nullptr, dock_sizing_open,
                    projects, project_build, workspace != nullptr,
                    assets && assets->has_code_project(),
                    !viewing_flow && session().document().script.has_value(),
                    assets && !viewing_flow && !session().document().models.empty());
    if (state.ribbon == 1 && !viewing_flow)
    {
        if (const auto& prompt = script_prompt; prompt && prompt->owner == session().identity())
        {
            append_widget_script_prompt(groups, *prompt, session().document().models);
        }
    }

    plan.stone_frames.push_back({4, y - 2, std::max(1.F, bounds.width - 8), groups.end() - y + 2});
    return compose_layout_menu(plan, bounds, groups.end());
}

/// @brief Reuse document and tool owners while changing their on-screen composition.
panel_plan editor_view::impl::compose_workspace_shell(ui::layout_rect bounds)
{
    if (view_models)
    {
        view_models->begin_panel_frame();
    }

    const auto& state = active_workspace_preferences();
    const auto index = static_cast<std::size_t>(state.active);
    shell_visible = false;
    if (flow)
    {
        flow->activate(state.active == workspace_mode::flow);
    }

    panel_plan plan;
    plan.palette = theme.context()->snapshot();
    plan.show_focus = true;
    if (bounds.width > 0 && bounds.height > 0)
    {
        background(plan, bounds);
        plan.controls.back().color_key = "background";
    }

    const bool viewing_flow = flow && flow->visible;
    const bool localizing = state.active == workspace_mode::localization && translations;
    const auto owner = viewing_flow ? flow->history().current().id
                       : localizing ? translations->owner()
                                    : filename(path());
    const char* workspace_name = workspace_names[index];
    const auto ribbon_top =
        compose_workspace_identity(plan, bounds.width, owner, workspace_name, viewing_flow);
    ribbon_row tabs{plan, {.y = ribbon_top, .width = bounds.width}};
    ribbon_tabs(tabs, state);
    auto y = tabs.end();
    if (project_settings)
    {
        compose_project_settings(plan,
                                 {bounds.x, y, bounds.width, std::max(1.F, bounds.height - y)});
        return plan;
    }

    if (project_prompt)
    {
        compose_project_prompt(plan, {bounds.x, y, bounds.width, std::max(1.F, bounds.height - y)});
        return plan;
    }

    if (!state.ribbon_collapsed)
    {
        y = compose_workspace_groups(plan, bounds, y, viewing_flow);
    }

    y = compose_document_tabs(plan, {.y = y, .width = bounds.width}, owner, viewing_flow);
    const ui::layout_rect area{8, y, std::max(1.F, bounds.width - 16),
                               std::max(1.F, bounds.height - y - 30)};
    arrange_workspace_docks(area);
    if (viewing_flow)
    {
        plan.preview = area;
        flow->append(plan, layout, paint, session(), false);
    }
    else if (state.active == workspace_mode::designer)
    {
        compose_designer(plan);
    }
    else if (state.active == workspace_mode::accessibility)
    {
        compose_accessibility(plan);
    }
    else if (state.active == workspace_mode::view_models && view_models)
    {
        compose_view_model_workspace(plan, area);
    }
    else if (localizing)
    {
        translations->append(plan, area, session(), layout);
    }
    else
    {
        plan.tool = ui::paint_snapshot{};
        const auto help = state.active == workspace_mode::view_models
                              ? "Open a writable project catalog to author ViewModels."
                          : state.active == workspace_mode::localization
                              ? "Open a writable project catalog to edit translations."
                              : "Open a Flow document to edit the graph.";
        if (area.height >= 32)
        {
            background(plan, area, help);
        }
    }

    compose_workspace_status(plan, bounds, y, owner, workspace_name);
    return plan;
}
} // namespace atlas::editor
