/** @file @brief Atlas UI editor chrome, input routing and immutable render handoff. */
#pragma once
#include "document_session.hpp"
#include "document_workspace.hpp"
#include "editor_clipboard.hpp"
#include "editor_theme.hpp"
#include "project_package.hpp"
#include <atlas/editor_flow/persistence.hpp>
#include <atlas/ui/accessibility_frame.hpp>
#include <atlas/ui_images/image_cache.hpp>
#include <atlas/ui_text/paint.hpp>
#include <future>

namespace atlas::renderer_content
{
struct image_data; ///< Immutable decoded pixels.
}

namespace atlas::editor
{
class tool_registry;    ///< Optional editor and project contributions.
class asset_repository; ///< Optional writable editor content origin.

/// @brief Values and Flow choices captured when the project settings prompt opens.
struct project_settings_data
{
    project_package_settings values; ///< Last saved project configuration.
    std::vector<std::pair<assets::asset_id, std::string>> flows; ///< Available startup graphs.
};

/// @brief Project-owned persistence for the modal form.
struct project_settings_actions
{
    std::function<std::optional<project_settings_data>()> load; ///< Reload on each open.
    std::function<bool(const project_package_settings&)> save;  ///< Commit to the project.
    std::function<bool()> encryption; ///< Open project credential and policy controls.
};

/// @brief Recoverable conflicts are reported without launching a cook or package.
enum class project_save_status : std::uint8_t
{
    saved,             ///< All dirty owners were saved.
    document_recovery, ///< A UI tab awaits an explicit recovery decision.
    flow_recovery      ///< The Flow owner has a pending checkpoint.
};

/// @brief Project operations provided by the editor host for the Project ribbon.
struct project_actions
{
    std::function<bool(const std::filesystem::path&)>
        create;                 ///< Choose and scaffold a new project folder.
    std::function<bool()> open; ///< Open an existing project descriptor.
    std::function<project_save_status()>
        save;                            ///< Persist dirty sources owned by the current project.
    project_settings_actions settings{}; ///< Settings for the current project.
    std::function<std::future<std::filesystem::path>(bool)> cook{}; ///< Cook saved project content.
    std::function<std::future<std::filesystem::path>(bool)>
        package{}; ///< Export a Windows distribution using the selected cook mode.
};

/// @brief A retained render packet contains only portable CPU values.
struct editor_frame final
{
    ui::layout_rect viewport;          ///< Full editor viewport in DIPs.
    std::vector<ui::paint_quad> quads; ///< Ordered chrome, preview, and label draws.
    std::shared_ptr<const ui_text::glyph_atlas> atlas; ///< Immutable masks shared across frames.
    std::shared_ptr<const renderer_content::image_data> inspector_pixels; ///< Sampled swatch.
    ui_images::image_frame document_pixels;     ///< Immutable sampled document textures.
    std::shared_ptr<const editor_frame> base{}; ///< Share unchanged chrome while dragging.
    std::optional<ui::drag_feedback> drag{};    ///< Render-only feedback; never a hit-test target.
    std::string drag_message{}; ///< Candidate placement and policy observed before release.
};

/// @brief Main-thread composition and editor control dispatch.
class editor_view
{
  public:
    editor_theme& theme(); ///< Chrome preferences; never aliases the document preview context.
    /// @brief Retain one authored session and its selected file.
    editor_view(document_session& session, jobs::job_system& jobs, std::filesystem::path file,
                const diagnostics::services& sinks, const tool_registry* tools = nullptr);
    /// @brief Bind lifecycle commands to the active workspace session.
    editor_view(document_workspace& workspace, jobs::job_system& jobs,
                const diagnostics::services& sinks, const tool_registry* tools = nullptr);
    /// @brief Opt into the workspace prototype with optional validated user preferences.
    bool enable_workspace_shell(std::string_view preferences = {},
                                std::function<bool(std::string_view)> persist = {});
    void bind_project_actions(project_actions actions); ///< Install Project ribbon handlers.
    void
    bind_clipboard(editor_clipboard clipboard); ///< Install the owner-thread clipboard transport.
    /// @brief Save every dirty session to recovery; failure keeps the editor open.
    [[nodiscard]] bool preserve();
    /// @brief Checkpoint every 30 seconds using the supplied monotonic owner time.
    void autosave(std::chrono::steady_clock::time_point now);
    /// @brief Attach type-oriented asset authoring before the first frame.
    void bind_assets(asset_repository& repository, std::filesystem::path root);
    /// @brief Attach an independently owned Flow document before routing graph gestures.
    void bind_flow(editor_flow::persistence& document, asset_repository* repository = nullptr,
                   std::shared_ptr<std::pmr::memory_resource> memory = {},
                   const std::string& identity_scope = {});
    /// @brief Discover typed actions/conditions from streamer-supplied immutable catalog sources.
    bool bind_flow_module(std::span<const scripting::source_asset> sources,
                          scripting::callable_module entry);
    /// @brief Attach the retained typed mount used only by explicit isolated Flow preview.
    bool bind_flow_preview(std::shared_ptr<streaming::catalog_streamer> storage,
                           std::shared_ptr<std::pmr::memory_resource> memory = {});
    ~editor_view(); ///< Retire UI and input on the main owner.
    void bind_accessibility(std::shared_ptr<accessibility::channel> source,
                            ui::accessible_text resolve = {}); ///< Borrow active-window ingress.
    void accessibility_coordinates(ui::accessibility_view coordinates); ///< Owner screen transform.
    /// @brief Publish an updated immutable packet after dispatching native input.
    [[nodiscard]] std::shared_ptr<const editor_frame>
    snapshot(const window::window_state& state, std::span<const input::event> events);

  private:
    class impl;                  ///< Editor panels and transient runtime state.
    std::unique_ptr<impl> impl_; ///< Composition details stay in the editor application.
};
} // namespace atlas::editor
