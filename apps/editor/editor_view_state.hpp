/** @file @brief Private owner state shared by editor presentation and document commands. */
#pragma once
#include "accessibility_inspector.hpp"
#include "accessibility_workspace.hpp"
#include "animation_panel.hpp"
#include "asset_panel.hpp"
#include "designer_authoring.hpp"
#include "editor_view.hpp"
#include "flow_panel.hpp"
#include "generation_inspector.hpp"
#include "localization_panel.hpp"
#include "palette_panel.hpp"
#include "panel_scene.hpp"
#include "theme_panel.hpp"
#include "tool_panel.hpp"
#include "view_model_panel.hpp"
#include "workspace_shell.hpp"
#include <map>

namespace atlas::editor
{
/// @brief One transient interaction in the View ribbon's Layout group.
enum class layout_menu : std::uint8_t
{
    closed, ///< Show the ribbon commands only.
    load,   ///< List named layouts for the active workspace.
    save,   ///< Edit a new preset name.
    replace ///< Await explicit confirmation for a duplicate name.
};

/// @brief Transient inputs owned by a single in-editor project prompt.
struct project_prompt_state
{
    input::text_entry name =
        input::text_entry::bounded<1020>(); ///< Encoded project folder component.
    input::text_entry location =
        input::text_entry::bounded<131072>();   ///< Editable parent path, including Unicode.
    std::filesystem::path destination;          ///< Last checked destination.
    std::string validation;                     ///< Destination validation.
    std::string message;                        ///< Latest clipboard or creation error.
    std::string name_caption, location_caption; ///< Owned shaped text including the active caret.
    bool shift = false, control = false;        ///< Held editor text modifiers.
};

/// @brief A confirmed Lua source belongs to the document that opened this ribbon prompt.
struct widget_script_prompt
{
    std::uint64_t owner;     ///< Stable document session identity.
    std::string destination; ///< Collision-free script-root-relative destination.
    std::size_t context = 0; ///< Explicitly displayed local ViewModel context choice.
};

/// @brief Editable fields for one settings prompt.
struct project_settings_state
{
    project_settings_data data; ///< Loaded settings and stable graph choices.
    std::array<input::text_entry, 5> fields{
        input::text_entry::bounded<1020>(), input::text_entry::bounded<128>(),
        input::text_entry::bounded<131072>(), input::text_entry::bounded<131072>(),
        input::text_entry::bounded<131072>()}; ///< Name, version and paths.
    std::array<std::string, 5> captions;       ///< Owned display text for the panel plan.
    std::string message;                       ///< Action result.
    std::size_t row = 0;                       ///< First visible row on short viewports.
    bool shift = false, control = false;       ///< Held text modifiers.
};

/// @brief Build mode and the one asynchronous operation admitted by this Ribbon.
struct project_build_state
{
    bool incremental = true;                    ///< Reuse the most recent compatible cook.
    bool packaging = false;                     ///< Select the active command's result label.
    std::future<std::filesystem::path> pending; ///< Worker owns copied source snapshots.
};

/// @brief Keep authored values, persistent file and render handoff on their proper owners.
class editor_view::impl
{
  public:
    /// @brief Borrow the application job pool and preserve the selected document path.
    impl(document_session& active, jobs::job_system& workers, std::filesystem::path path,
         const diagnostics::services& destinations, const tool_registry* sources)
        : legacy_session{&active}, jobs{workers}, file{std::move(path)}, sinks{destinations},
          theme{sinks}, layout{jobs.dispatcher(), {}, {}, sinks},
          paint{jobs.dispatcher(), {}, {}, sinks}, tools{sources}, drag{{}, {}, sinks}
    {
        if (tools)
        {
            if (const auto& definition = tools->shell())
            {
                shell = std::make_unique<tool_panel>(*definition, true, sinks, theme.context());
            }

            if (!shell || !shell->valid())
            {
                shell.reset();
                diagnostics::write(sinks, diagnostics::log_level::warning, "editor.shell",
                                   "Invalid or unavailable editor shell");
                status = "Recovery mode";
            }
        }
    }

    void execute_controls(
        std::span<const control_action> commands); ///< Retire input before owner mutation.
    void execute(const control_action& action);    ///< Run only outside Atlas event callbacks.
    void rebuild(ui::layout_rect viewport, float scale); ///< Publish complete chrome candidate.
    void prepare_snapshot(ui::layout_rect bounds, float density); ///< Refresh assets and chrome.
    void publish(panel_plan& plan, ui::layout_rect bounds,
                 float scale); ///< Replace chrome atomically.
    void compose_flow(panel_plan& plan,
                      ui::layout_rect bounds); ///< Graph tool and explicit mode switch.
    void compose_workspace(panel_plan& plan,
                           ui::layout_rect bounds); ///< Document lifecycle chrome.
    /// @brief Append the workspace identity and return the top of the ribbon tabs.
    float compose_workspace_identity(panel_plan& plan, float width, const std::string& owner,
                                     const char* workspace_name, bool viewing_flow);
    panel_plan compose_workspace_shell(ui::layout_rect bounds); ///< Opt-in ribbon and docks.
    /// @brief Append the expanded ribbon and return the top of the document strip.
    float compose_workspace_groups(panel_plan& plan, ui::layout_rect bounds, float y,
                                   bool viewing_flow);
    /// @brief Compose the workspace footer with the current owner or command status.
    void compose_workspace_status(panel_plan& plan, ui::layout_rect bounds, float y,
                                  const std::string& owner, const char* workspace_name);
    /// @brief Arrange schema authoring, widget references and the fitted preview.
    void compose_view_model_workspace(panel_plan& plan, ui::layout_rect area);
    /// @brief Calculate transient dock geometry for the current tool and window.
    void arrange_workspace_docks(ui::layout_rect area);
    /// @brief Route schema commands independently of widget editing commands.
    bool execute_view_model_action(const control_action& action);
    /// @brief Route translation commands to the active collection in its workspace.
    bool execute_localization_action(const control_action& action);
    /// @brief Route project and widget code actions by their owning document.
    bool execute_code_action(const control_action& action);
    /// @brief Reveal the contextual Inspector when starting material authoring.
    void reveal_material_inspector(const control_action& action);
    /// @brief Route generic element and pagination commands to the editor session.
    void execute_element_action(const control_action& action);
    /// @brief Append the document strip and return the top of the authoring surface.
    float compose_document_tabs(panel_plan& plan, ui::layout_rect strip, const std::string& owner,
                                bool viewing_flow);
    void compose_designer(panel_plan& plan);      ///< Contextual Designer docks.
    void compose_accessibility(panel_plan& plan); ///< Semantic tree, preview and findings.
    /// @brief Publish the authored dock panels and their shared geometry.
    void compose_designer_docks(panel_plan& plan, panel_plan& panels, bool inspector_has_header);
    void compose_dock_splitters(panel_plan& plan); ///< Shared interactive dock dividers.
    bool execute_accessibility_workspace(const control_action& action); ///< Route semantic tools.
    bool
    execute_workspace_shell(const control_action& action);     ///< Validate and route shell intent.
    void execute_ribbon_command(const control_action& action); ///< Change ribbon or dock state.
    /// @brief Dispatch the project commands owned by the active window.
    void execute_project_ribbon_command(std::string_view target);
    void project_prompt_command(std::string_view target); ///< Open, browse, confirm or cancel.
    void widget_script_command(std::string_view target);  ///< Stage or attach a widget Lua source.
    void compose_project_prompt(panel_plan& plan, ui::layout_rect bounds); ///< Shared chrome form.

    /// @brief Admit every saved field before replacing the current settings draft.
    void open_project_settings();
    void project_settings_command(std::string_view target); ///< Change the modal settings draft.
    void compose_project_settings(panel_plan& plan, ui::layout_rect bounds); ///< Themed settings.
    bool save_project(); ///< Report recovery conflicts before saving or starting an export.
    void project_build_command(std::string_view target); ///< Run or configure a Ribbon build tool.
    bool poll_project_build(); ///< Collect the finished build on the editor owner.
    input::text_entry* project_settings_field(std::string_view target); ///< Find a text control.
    input::text_entry* focused_project_field(); ///< Resolve the active modal's text focus.

    /// @brief Report whether a project form currently owns workspace input.
    [[nodiscard]] bool project_modal() const noexcept
    {
        return project_prompt.has_value() || project_settings.has_value();
    }

    bool
    route_project_prompt(std::span<const input::event> events,
                         std::vector<input::event>& forwarded); ///< Isolate modal keyboard input.
    void execute_layout_command(std::string_view target); ///< Manage one named-layout interaction.
    void close_layout_menu(); ///< Return focus to the command that opened the interaction.
    /// @brief Route layout input while forwarding ordinary navigation and pointer events.
    bool route_layout_input(std::span<const input::event> events,
                            std::vector<input::event>& forwarded);
    /// @brief Capture localization input and restore focus to an authored control.
    bool route_localization_input(std::span<const input::event>& events,
                                  std::vector<input::event>& forwarded);
    bool select_preview(std::span<const input::event> events); ///< Pick through shared paint.
    /// @brief Route walkthrough input or pick the authored element in the preview.
    bool route_inspection_input(std::span<const input::event>& events,
                                std::vector<input::event>& forwarded);
    /// @brief Rebuild the chrome and replace its stale semantic contribution.
    bool rebuild_after_input(ui::layout_rect bounds, float scale, ui::accessibility_frame* frame,
                             std::size_t checkpoint);
    /// @brief Append the picker or naming controls immediately below their trigger.
    float compose_layout_menu(panel_plan& plan, ui::layout_rect bounds, float top);
    workspace_preferences& active_workspace_preferences(); ///< Require an enabled shell.
    bool change_workspace(workspace_preferences next); ///< Persist preferences before publication.
    void remember_workspace_selection(); ///< Snapshot the departing mode's authored selection.
    void restore_workspace_selection(bool document_changed); ///< Revalidate the arriving selection.
    void restore_workspace_bookmarks(); ///< Resolve saved selections against host-opened sources.
    void
    checkpoint_workspace_selection(); ///< Publish the latest bookmarks without editing sources.
    void cycle_tool();                ///< Switch to the next valid contribution or the preview.
    void refresh_theme();             ///< Refresh colors without reconstructing the input tree.
    bool commit_drop(const ui::drop_request& request); ///< One native editor document transaction.
    /// @brief Route Designer input before the chrome receives the remaining events.
    bool designer_input(std::span<const input::event> events, std::vector<input::event>& forwarded);
    std::shared_ptr<const editor_frame> presentation(); ///< Shared base plus small drag feedback.
    bool dispatch(std::span<const input::event> events,
                  ui::accessibility_frame* accessibility = nullptr); ///< Serial Lua and host input.
    std::optional<bool>
    route_packets(std::span<const ui::input_event> packets,
                  std::span<ui::input_session* const> views,
                  ui::accessibility_frame* accessibility); ///< Window-domain dispatch/cleanup.
    generation_inspector generation_fields; ///< Staged homogeneous generation settings.
    designer_authoring designer;            ///< Designer commands and owner-scoped drafts.
    std::optional<input::device_identity> preview_press; ///< Pointer gesture inside the Designer.
    accessibility_inspector accessibility_fields;        ///< Private staged inspector transaction.
    accessibility_inspector workspace_accessibility_fields; ///< Dedicated workspace draft.
    accessibility_workspace semantic_workspace;             ///< Revision-scoped private preview.
    theme_panel theme_fields; ///< Chrome preferences, independent from the selected UI document.
    std::unique_ptr<palette_panel>
        project_palettes;                          ///< Project-owned assets and preview selection.
    std::unique_ptr<view_model_panel> view_models; ///< Reused workspace and dock draft owner.
    std::unique_ptr<localization_panel> translations; ///< Collection drafts and preview selection.
    std::shared_ptr<accessibility::channel>
        accessibility_channel;                          ///< Active window endpoint, not native UI.
    ui::accessibility_view accessibility_coordinates{}; ///< Captured client-to-screen transform.
    ui::accessible_text accessible_text; ///< Optional owner-local localization resolver.
    bool custom_accessible_text = false; ///< Explicit lookup rather than key display fallback.
    std::uint64_t focus_owner = 0; ///< Exclusive accessible/input tree across panel lifetimes.

    /// @brief Resolve the active owner only after pending UI routes finish.
    document_session& session()
    {
        return workspace ? workspace->active() : *legacy_session;
    }

    /// @brief Bind persistence to the same owner as the currently displayed history.
    const std::filesystem::path& path() const
    {
        return workspace ? workspace->path() : file;
    }

    bool execute_document(control_kind kind);  ///< Handle document lifecycle commands.
    void compose_inspectors(panel_plan& plan); ///< Compose one mutually exclusive inspector page.
    bool execute_inspector(
        const control_action& action); ///< Dispatch dedicated color/accessibility inspectors.
    bool new_session(); ///< Create a collision-checked source target beside the active document.

    document_session* legacy_session;        ///< Compatibility owner when no workspace is supplied.
    document_workspace* workspace = nullptr; ///< Application-owned sessions outlive this view.
    std::uint64_t next_document = 1;         ///< Monotonic candidate suffix for New.
    std::chrono::steady_clock::time_point next_autosave =
        std::chrono::steady_clock::now() + std::chrono::seconds{30}; ///< Owner checkpoint deadline.
    jobs::job_system& jobs;      ///< Used for native streamer reads and joined layout work.
    std::filesystem::path file;  ///< Explicit host-selected document file.
    diagnostics::services sinks; ///< Logs and profile destinations.
    editor_theme theme;          ///< Shared chrome context, never passed to the project preview.
    std::uint64_t theme_revision = 0;    ///< Last palette published in the immutable editor packet.
    ui::layout_engine layout;            ///< Shared engine, reused by chrome and preview.
    ui::paint_engine paint;              ///< Shared ordered paint preparation.
    std::unique_ptr<panel_scene> chrome; ///< Cached controls and immutable packet.
    animation_panel animations;          ///< Widget-local timeline view state.
    ui::layout_rect viewport;            ///< Last logical extent.
    float density = 0;                   ///< Last physical/logical ratio.
    std::size_t page = 0;                ///< Hierarchy page.
    bool rejected_input = false;         ///< Physical input was rejected before command execution.
    std::string status;                  ///< Short ASCII result for the toolbar.
    const tool_registry* tools;          ///< Origin mounts outlive every panel.
    std::unique_ptr<tool_panel> shell;   ///< Authored editor chrome and its Lua behavior.
    bool shell_visible = false;          ///< Authored shell owns input only when it is arranged.
    std::unique_ptr<tool_panel> active_tool; ///< Current independent contribution.
    std::size_t tool_index = 0;              ///< Zero displays the document preview.
    std::unique_ptr<asset_panel>
        assets;                  ///< Browser state references the host's durable repository.
    ui::layout_rect tool_bounds; ///< Last arranged contribution viewport.
    std::function<std::shared_ptr<streaming::catalog_streamer>()>
        flow_mount; ///< Current catalog snapshot factory.
    /// @brief Snapshot the participating UI drafts when Flow applies.
    std::function<std::shared_ptr<streaming::catalog_streamer>()> flow_draft_mount;
    ui::drag_drop_session drag;       ///< One native-window interaction domain across panels.
    std::uint64_t input_frame = 0;    ///< Domain identity is independent of panel reconstruction.
    std::unique_ptr<flow_panel> flow; ///< Optional persistent Atlas graph tool.
    std::optional<workspace_preferences>
        workspace_shell{};                              ///< Active prototype layout, if enabled.
    std::optional<project_prompt_state> project_prompt; ///< Present only during project creation.
    std::optional<widget_script_prompt> script_prompt;  ///< Present until confirmed or cancelled.
    std::optional<project_settings_state> project_settings; ///< Open modal draft.
    project_build_state project_build;                      ///< Independent project build commands.
    editor_clipboard clipboard; ///< Shared native or test clipboard transport.
    project_actions projects;   ///< Actions available for the current project context.
    std::function<bool(std::string_view)> persist_workspace{}; ///< Host atomic preference writer.
    /// @brief Logical focus for each workspace, without retaining retired tree handles.
    std::array<std::optional<control_action>, workspace_names.size()> workspace_focus{};
    std::array<std::size_t, workspace_names.size()> workspace_pages{}; ///< Hierarchy pagination.
    /// @brief Element selections keyed by the live document and workspace.
    std::map<std::pair<std::uint64_t, workspace_mode>, std::string> workspace_selections{};
    std::array<workspace_bookmark, workspace_names.size()>
        workspace_bookmarks{};                      ///< Pending targets.
    std::optional<control_action> restored_focus{}; ///< One-shot focus override after a transition.
    workspace_regions workspace_geometry{};         ///< Last arranged splitter extents.
    std::size_t document_page = 0;                  ///< Page in the document tab strip.
    bool dock_sizing_open = false;                  ///< Expanded keyboard sizing controls in View.
    layout_menu layout_popup = layout_menu::closed; ///< View-owned transient interaction.
    input::text_entry layout_name =
        input::text_entry::bounded<layout_name_bytes>(); ///< Uncommitted UTF-8 name.
    std::size_t layout_offset = 0;                       ///< First visible preset in the dropdown.
    std::size_t layout_rows = 1; ///< Presets that fit in the currently arranged dropdown.
    std::uint64_t tab_owner = 0; ///< Scroll the active tab into view after owner changes.
};

} // namespace atlas::editor
