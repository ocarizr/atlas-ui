/** @file @brief Main-owned editor window, storage and joined render-thread lifecycle. */
#include "editor_host.hpp"
#include "accessibility_window.hpp"
#include "asset_files.hpp"
#include "document_file.hpp"
#include "editor_graphics.hpp"
#include "editor_launch.hpp"
#include "editor_project_actions.hpp"
#include "flow_project.hpp"
#include "graphics_smoke_watchdog.hpp"
#include "project_assets.hpp"
#include "project_editor.hpp"
#include "theme_storage.hpp"
#include "tool_registry.hpp"
#include <algorithm>
#include <atlas/application/entry_point.hpp>
#include <atlas/application/runtime_literal.hpp>
#include <atlas/memory/runtime_resource.hpp>
#include <atlas/render_host/guarded_handler.hpp>
#include <thread>

namespace atlas::editor
{
namespace
{
/// @brief Keep hidden-window accessibility publication in step with editor snapshots.
void submit_editor_frame(editor_view& view, editor_frames::loop& loop,
                         const window::window_state& state, const input::event_batch& input,
                         application::accessibility_window& accessible, std::uint64_t& frame)
{
    view.accessibility_coordinates(accessible.coordinates());
    bool published = true;
    if (!state.minimized && state.width != 0 && state.height != 0)
    {
        if (loop.try_submit({frame, state, view.snapshot(state, input.values())}))
        {
            ++frame;
        }
    }
    else if (const auto previous = accessible.source()->read();
             !previous || !previous->nodes().empty())
    {
        // Hiding a window replaces its publication without draining owner input.
        published = accessible.source()->publish({}).has_value();
    }

    if (published)
    {
        accessible.notify();
    }
}

/// @brief Keep pumping native messages during rendering and shutdown.
bool render_frames(window::window& window, editor_view& view, editor_frames::loop& loop,
                   const std::atomic<std::uint64_t>& presented, bool smoke,
                   const diagnostics::services& sinks,
                   application::accessibility_window& accessible)
{
    bool failed = false;
    const auto pump = [&]() noexcept
    {
        if (!window.poll_events().error.ok() || !window.wait_for_events(1).ok())
        {
            failed = true;
        }
    };
    std::uint64_t frame = 1;
    const auto start = std::chrono::steady_clock::now();
    graphics_smoke_watchdog watchdog{start};
    auto close_retry = start;
    bool pending_close = false;
    while (!loop.finished())
    {
        const auto state = window.poll_events();
        if (!state.error.ok())
        {
            failed = true;
            break;
        }

        const auto now = std::chrono::steady_clock::now();
        view.autosave(now);
        pending_close |= state.close_requested;
        const bool closing =
            pending_close || (smoke && presented.load(std::memory_order_relaxed) >= 3);
        if (closing && now >= close_retry)
        {
            if (smoke || view.preserve())
            {
                break;
            }

            close_retry = now + std::chrono::seconds{1};
            if (!window.cancel_close().ok())
            {
                failed = true;
                break;
            }
        }

        const auto input = window.take_input();
        if (!input.has_value())
        {
            failed = true;
            break;
        }

        submit_editor_frame(view, loop, state, *input.value_if(), accessible, frame);
        if (!window.wait_for_events(state.minimized ? 16U : 1U).ok())
        {
            failed = true;
            break;
        }

        if (smoke && watchdog.expired(std::chrono::steady_clock::now(),
                                      presented.load(std::memory_order_relaxed)))
        {
            diagnostics::write(sinks, diagnostics::log_level::error, "editor",
                               ATLAS_RUNTIME_LITERAL("Editor graphics smoke test timed out"));
            failed = true;
            break;
        }
    }

    const auto result = loop.try_stop_and_join(pump);
    if (!result.has_value())
    {
        diagnostics::write(sinks, diagnostics::log_level::error, "editor",
                           ATLAS_RUNTIME_LITERAL("Render lifecycle failed"));
        failed = true;
    }

    if (failed && !smoke)
    {
        (void)view.preserve();
    }

    return !failed;
}

/// @brief Keep native window and render-loop lifetimes inside one joined presentation scope.
bool present_editor(editor_view& view, jobs::job_system& workers, const launch_options& options,
                    const diagnostics::services& sinks)
{
    std::string title = ATLAS_RUNTIME_LITERAL("Atlas Editor");
    if (!options.project_file.empty())
    {
        const auto name = options.asset_root.filename().u8string();
        title += " - ";
        title.append(name.begin(), name.end());
    }

    window::window window{{title, 960, 540, !options.smoke}};
    if (!window.valid())
    {
        return false;
    }

    application::accessibility_window accessible{window, sinks};
    view.bind_accessibility(accessible.source());
    const auto target = window.share_presentation();
    std::atomic<std::uint64_t> presented{0};
    editor_frames::loop loop{render_host::guarded_factory<editor_frames>(
                                 [&]
                                 {
                                     auto created = std::make_unique<editor_graphics>(
                                         target, workers, options.warp || options.smoke, sinks,
                                         presented);
                                     if (!created->ready())
                                     {
                                         created.reset();
                                     }

                                     return created;
                                 }),
                             {},
                             sinks};
    return render_frames(window, view, loop, presented, options.smoke, sinks, accessible);
}

/// @brief Own the editor's typed repository and preview mount through launch.
struct editor_assets_scope
{
    std::filesystem::path root;                   ///< Workspace root passed to authoring services.
    std::unique_ptr<asset_repository> repository; ///< Editor-owned catalog and persistence service.
    std::shared_ptr<streaming::catalog_streamer> preview; ///< Streamed preview snapshot.
};

/// @brief Keep project mount failures fatal and retain standalone preview recovery.
editor_assets_scope open_editor_assets(const launch_options& options,
                                       const application::project_descriptor* project,
                                       jobs::job_system& workers,
                                       const std::shared_ptr<memory::runtime_resource>& memory,
                                       const diagnostics::services& sinks)
{
    editor_assets_scope content;
    std::error_code path_error;
    content.root = std::filesystem::absolute(
        options.asset_root.empty() ? options.files.back().parent_path() / "editor_assets"
                                   : options.asset_root,
        path_error);
    if (path_error)
    {
        return {};
    }

    auto catalog =
        assets::catalog::compile({assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23")});
    if (project && options.smoke)
    {
        const auto initial = application::read_project_catalog(*project, workers, sinks);
        if (!initial)
        {
            return {};
        }

        catalog = *initial;
        auto mount = application::prepare_project_mount(*project, catalog, sinks);
        if (!mount)
        {
            return {};
        }

        content.preview = std::make_shared<streaming::catalog_streamer>(
            workers, catalog, std::move(*mount), streaming::streamer_limits{}, memory, sinks);
    }
    else if (project)
    {
        content.repository = open_asset_repository(*project, workers, sinks);
        if (!content.repository)
        {
            return {};
        }

        content.preview = mount_editor_assets(*content.repository, content.root, workers, sinks);
    }
    else if (!options.smoke)
    {
        content.repository = open_asset_repository(content.root, workers, sinks);
        if (!content.repository)
        {
            return {};
        }

        content.preview = mount_editor_assets(*content.repository, content.root, workers, sinks);
        if (!content.preview)
        {
            diagnostics::write(sinks, diagnostics::log_level::warning, "editor.assets",
                               "Preview mount unavailable");
        }
    }

    if (project && !content.preview)
    {
        return {};
    }

    if (!content.preview)
    {
        content.preview = std::make_shared<streaming::catalog_streamer>(
            workers, catalog, streaming::storage_mount{}, streaming::streamer_limits{}, memory,
            sinks);
    }

    return content;
}

} // namespace

#ifdef ATLAS_NATIVE_PROJECT_PACKAGING
/// @brief Capture the current graph and palette on their authoring owner.
std::optional<project_package_sources> capture_project_build(const project_action_context& context,
                                                             assets::asset_id flow)
{
    project_package_sources sources;
    if (context.flow && !flow.local)
    {
        const auto candidate = context.flow->edit().compile();
        if (!candidate || !candidate->conditions().empty())
        {
            return {};
        }

        sources.flow = candidate->xml();
        if (sources.flow.empty())
        {
            return {};
        }
    }

    const auto palette = context.workspace.active_id()
                             ? context.workspace.active().palette_context()->snapshot()
                             : restore_project_palette(*context.repository, context.asset_root,
                                                       context.workers, context.sinks);
    if (!palette)
    {
        return {};
    }

    sources.palette = ui_content::write_palette_xml(*palette);
    if (sources.palette.empty())
    {
        return {};
    }

    return sources;
}

#endif

namespace
{
/// @brief Mount the editor's preview catalog and compose one application-owned worker pool.
ui_content::construction preview_options(streaming::catalog_streamer& storage,
                                         std::shared_ptr<memory::runtime_resource> memory,
                                         const diagnostics::services& sinks,
                                         std::shared_ptr<const ui::palette> colors)
{
    ui_content::construction result{storage};
    result.memory = std::move(memory);
    result.diagnostics = sinks;
    result.palette = std::make_shared<ui::palette_context>(std::move(colors), sinks);
    return result;
}

/// @brief Write through the atomic editor storage boundary and propagate failures to the owner.
struct workspace_preferences_writer
{
    std::filesystem::path path; ///< Resolved per-user preference file.

    /// @brief Ensure the preference directory exists before replacing the file.
    bool operator()(std::string_view bytes) const
    {
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        return !error && write_editor_source(path, bytes);
    }
};

/// @brief Load per-user shell geometry when the prototype is enabled.
void open_workspace_preferences(editor_view& view, const launch_options& options,
                                jobs::job_system& jobs, const diagnostics::services& sinks)
{
    if (!options.workspace_shell)
    {
        return;
    }

    if (options.smoke)
    {
        view.enable_workspace_shell();
        return;
    }

    const auto editor_path = editor_preferences_path();
    if (!editor_path.empty())
    {
        auto path = editor_path.parent_path() / "workspace.yaml";
        const bool exists = document_exists(path);
        const auto bytes = exists ? read_editor_source(path, jobs, sinks) : "";
        if ((!exists || !bytes.empty()) &&
            view.enable_workspace_shell(bytes, workspace_preferences_writer{std::move(path)}))
        {
            return;
        }
    }

    diagnostics::write(sinks, diagnostics::log_level::warning, "editor.workspace",
                       "Could not load preferences");
    view.enable_workspace_shell();
}

/// @brief Mount the editor's preview catalog and compose one application-owned worker pool.
bool run(const launch_options& options, const application::project_descriptor* project,
         const diagnostics::services& sinks)
{
    const auto memory = memory::make_runtime_resource();
    jobs::job_system_options policy;
    policy.worker_count = std::clamp(std::thread::hardware_concurrency(), 1U, 4U);
    policy.scratch.upstream = memory.get();
    jobs::job_system workers{policy};
    if (!workers.initialization().has_value())
    {
        return false;
    }

    auto [asset_root, repository, preview_sources] =
        open_editor_assets(options, project, workers, memory, sinks);
    if (!preview_sources || !preview_sources->valid())
    {
        return false;
    }

    auto storage = launch_document_storage(options, project, workers, sinks);
    const auto colors = repository
                            ? restore_project_palette(*repository, asset_root, workers, sinks)
                            : default_project_palette();
    document_workspace workspace{preview_options(*preview_sources, memory, sinks, colors),
                                 std::move(storage)};
    if (!open_launch_documents(workspace, options))
    {
        return false;
    }

    const auto path = workspace.path();
    const tool_registry tools{{installed_tools_root(), options.smoke || project
                                                           ? std::filesystem::path{}
                                                           : path.parent_path() / "editor_tools"},
                              workers,
                              sinks};
    std::unique_ptr<editor_flow::persistence> flow;
    if (!options.smoke)
    {
        std::error_code error;
        const auto graph = std::filesystem::absolute(
            options.flow.empty() ? path.parent_path() / "atlas-flow.xml" : options.flow, error);
        if (error)
        {
            return false;
        }

        flow = open_flow_document(graph, workers, sinks, options.recover_flow, project);
        if (!flow)
        {
            return false;
        }
    }

    editor_view view{workspace, workers, sinks, &tools};
    view.bind_clipboard(native_editor_clipboard());
    if (!options.smoke)
    {
        open_theme_preferences(view.theme(), workers, sinks);
    }

    if (repository)
    {
        view.bind_assets(*repository, asset_root);
    }

    if (flow)
    {
        view.bind_flow(*flow, repository.get(), memory);
        if (!view.bind_flow_preview(preview_sources, memory))
        {
            return false;
        }
    }

    if (options.flow_actions && repository)
    {
        if (!load_flow_module(view, *options.flow_actions, repository->snapshot(),
                              *preview_sources))
        {
            return false;
        }
    }

    view.bind_project_actions(
        make_project_actions({project, repository.get(), flow.get(), workspace, asset_root, workers,
                              sinks, options.warp}));
    open_workspace_preferences(view, options, workers, sinks);
    return present_editor(view, workers, options, sinks);
}
} // namespace

/// @brief Preserve the existing process smoke contract and launch the editor by default.
int run_editor(int argc, char** argv)
{
    if (argc == 2 && std::string_view{argv[1]} == "--smoke-test")
    {
        return application::run_application(application::application_kind::editor, argc, argv);
    }

    auto log = std::make_shared<diagnostics::logger>();
    auto parsed = parse_options({argv + 1, static_cast<std::size_t>(argc - 1)});
    if (const auto* error = parsed.error_if())
    {
        (void)log->write(diagnostics::log_level::error, "editor", *error);
        return 1;
    }

    auto& options = *parsed.value_if();
    if (options.help)
    {
        (void)log->write(diagnostics::log_level::info, "editor",
                         ATLAS_RUNTIME_LITERAL(
                             "Options: --project <atlas.project.yaml>, --document <file> "
                             "(repeatable), --asset-root <directory>, "
                             "--flow <file>, --recover-flow, --flow-actions <script-asset-id>, "
                             "--recover, --warp, --workspace-shell, --classic-shell, --smoke-test, "
                             "--graphics-smoke-test"));
        return 0;
    }

    std::optional<application::project_descriptor> project;
    if (!options.project_file.empty())
    {
        project = application::load_project_descriptor(options.project_file);
        if (!project)
        {
            return 1;
        }
    }

    if (!resolve_launch_paths(options, project ? &*project : nullptr))
    {
        return 1;
    }

    if (!run(options, project ? &*project : nullptr, {log, {}}))
    {
        (void)log->write(
            diagnostics::log_level::error, "editor",
            ATLAS_RUNTIME_LITERAL("Editor window creation or event processing failed"));
        return 1;
    }

    return 0;
}
} // namespace atlas::editor
