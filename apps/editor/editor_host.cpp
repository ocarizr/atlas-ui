/** @file @brief Main-owned editor window, storage and joined render-thread lifecycle. */
#include "editor_host.hpp"
#include "accessibility_window.hpp"
#include "asset_files.hpp"
#include "document_file.hpp"
#include "editor_graphics.hpp"
#include "flow_project.hpp"
#include "graphics_smoke_watchdog.hpp"
#include "project_assets.hpp"
#include "project_commands.hpp"
#include "project_editor.hpp"
#include "theme_storage.hpp"
#include "tool_registry.hpp"
#include <algorithm>
#include <atlas/application/entry_point.hpp>
#include <atlas/application/runtime_literal.hpp>
#include <atlas/memory/memory_resource.hpp>
#include <thread>

namespace atlas::editor
{
namespace
{
/// @brief Explicit document target and graphics preferences.
struct launch_options
{
    std::vector<std::filesystem::path>
        files;            ///< Selected files, each owning an independent session.
    bool recover = false; ///< Restore the active document's checkpoint only by explicit request.
    std::filesystem::path asset_root;              ///< Optional explicit editor content origin.
    std::filesystem::path project_file;            ///< Explicit external project descriptor.
    std::filesystem::path flow;                    ///< Independent graph authoring target.
    std::optional<assets::asset_ref> flow_actions; ///< Optional typed callable entrypoint.
    bool recover_flow =
        false;         ///< Explicit graph checkpoint restoration, independent of UI recovery.
    bool warp = false; ///< Force software rendering.
    bool workspace_shell = false; ///< Opt-in UX readiness prototype.
    bool smoke = false;           ///< Hidden bounded native render exercise.
    bool help = false;            ///< Print command-line usage.
};

/// @brief Parse editor options before touching native graphics or storage.
launch_options parse_options(int argc, char** argv)
{
    launch_options options;
    std::optional<bool> shell;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view argument = argv[i];
        if (argument == "--document" && i + 1 < argc)
        {
            options.files.emplace_back(argv[++i]);
        }
        else if (argument == "--recover")
        {
            options.recover = true;
        }
        else if (argument == "--asset-root" && i + 1 < argc)
        {
            options.asset_root = argv[++i];
        }
        else if (argument == "--project")
        {
            if (i + 1 == argc || std::string_view{argv[i + 1]}.empty() ||
                std::string_view{argv[i + 1]}.starts_with("--") || !options.project_file.empty())
            {
                throw std::invalid_argument("--project requires exactly one descriptor path");
            }

            options.project_file = argv[++i];
        }
        else if (argument == "--flow" && i + 1 < argc)
        {
            options.flow = argv[++i];
        }
        else if (argument == "--recover-flow")
        {
            options.recover_flow = true;
        }
        else if (argument == "--flow-actions" && i + 1 < argc)
        {
            options.flow_actions =
                assets::asset_ref{assets::parse_id(argv[++i]), assets::asset_type::script};
        }
        else if (argument == "--warp")
        {
            options.warp = true;
        }
        else if (argument == "--workspace-shell" || argument == "--classic-shell")
        {
            shell = argument == "--workspace-shell";
        }
        else if (argument == "--graphics-smoke-test")
        {
            options.smoke = true;
        }
        else if (argument == "--help")
        {
            options.help = true;
        }
        else
        {
            throw std::invalid_argument(ATLAS_RUNTIME_LITERAL("Unknown editor option; use --help"));
        }
    }

    options.workspace_shell = shell.value_or(!options.smoke);
    return options;
}

/// @brief Resolve explicit project authoring paths before the host starts allocating resources.
void resolve_launch_paths(launch_options& options, const application::project_descriptor* project)
{
    if (!project)
    {
        if (options.files.empty())
        {
            options.files.emplace_back("atlas-ui.xml");
        }

        return;
    }

    if (!options.asset_root.empty())
    {
        throw std::invalid_argument("--project and --asset-root cannot be combined");
    }

    options.asset_root = project->root();
    if (options.files.empty())
    {
        options.files.push_back(project->source_root("ui") / "atlas-ui.xml");
    }

    for (auto& file : options.files)
    {
        file = project_document_path(*project, file);
        (void)project_document_path(*project, recovery_path(file));
    }

    const auto graph = options.flow.empty() ? project->source_root("flow") / "atlas-flow.xml"
                                            : project->root() / options.flow;
    options.flow = application::authorize_project_source(*project, "flow", graph);
    (void)application::authorize_project_source(*project, "flow",
                                                editor_flow::recovery_path(options.flow));
}

/// @brief Keep pumping native messages during rendering and shutdown.
void render_frames(window::window& window, editor_view& view, render_host::render_loop& loop,
                   const std::atomic<std::uint64_t>& presented, bool smoke,
                   const diagnostics::services& sinks,
                   application::accessibility_window& accessible)
{
    const auto pump = [&]
    {
        window.poll_events();
        window.wait_for_events(1);
    };
    try
    {
        std::uint64_t frame = 1;
        const auto start = std::chrono::steady_clock::now();
        graphics_smoke_watchdog watchdog{start};
        auto close_retry = start;
        bool pending_close = false;
        while (!loop.finished())
        {
            const auto state = window.poll_events();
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
                window.cancel_close();
            }

            const auto input = window.take_input();
            view.accessibility_coordinates(accessible.coordinates());
            if (!state.minimized && state.width != 0 && state.height != 0)
            {
                if (loop.try_submit({frame, state, view.snapshot(state, input.values())}))
                {
                    ++frame;
                }
            }
            else if (!accessible.source()->read()->nodes().empty())
            {
                accessible.source()->publish({});
            }

            accessible.notify();

            window.wait_for_events(state.minimized ? 16U : 1U);
            if (smoke && watchdog.expired(std::chrono::steady_clock::now(),
                                          presented.load(std::memory_order_relaxed)))
            {
                throw std::runtime_error(
                    ATLAS_RUNTIME_LITERAL("Editor graphics smoke test timed out"));
            }
        }
    }
    catch (...)
    {
        const auto error = std::current_exception();
        if (!smoke)
        {
            (void)view.preserve();
        }

        try
        {
            loop.stop_and_join(pump);
        }
        catch (...)
        {
            diagnostics::write(sinks, diagnostics::log_level::error, "editor",
                               ATLAS_RUNTIME_LITERAL(
                                   "Render cleanup also failed while handling the original error"));
        }

        std::rethrow_exception(error);
    }

    loop.stop_and_join(pump);
}

/// @brief Keep native window and render-loop lifetimes inside one joined presentation scope.
void present_editor(editor_view& view, jobs::job_system& workers, const launch_options& options,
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
    application::accessibility_window accessible{window, sinks};
    view.bind_accessibility(accessible.source());
    const auto target = window.share_presentation();
    std::atomic<std::uint64_t> presented{0};
    render_host::render_loop loop{[&]
                                  {
                                      return std::make_unique<editor_graphics>(
                                          target, workers, options.warp || options.smoke, sinks,
                                          presented);
                                  },
                                  {},
                                  sinks};
    render_frames(window, view, loop, presented, options.smoke, sinks, accessible);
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
                                       const std::shared_ptr<std::pmr::memory_resource>& memory,
                                       const diagnostics::services& sinks)
{
    editor_assets_scope content;
    content.root = std::filesystem::absolute(
        options.asset_root.empty() ? options.files.back().parent_path() / "editor_assets"
                                   : options.asset_root);
    auto catalog =
        assets::catalog::compile({assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23")});
    if (project && options.smoke)
    {
        catalog = application::read_project_catalog(*project, workers, sinks);
        content.preview = std::make_shared<streaming::catalog_streamer>(
            workers, catalog, application::prepare_project_mount(*project, catalog, sinks),
            streaming::streamer_limits{}, memory, sinks);
    }
    else if (project)
    {
        content.repository = open_asset_repository(*project, workers, sinks);
        content.preview = mount_editor_assets(*content.repository, content.root, workers, sinks);
    }
    else if (!options.smoke)
    {
        content.repository = open_asset_repository(content.root, workers, sinks);
        try
        {
            content.preview =
                mount_editor_assets(*content.repository, content.root, workers, sinks);
        }
        catch (const std::exception& error)
        {
            diagnostics::write(sinks, diagnostics::log_level::warning, "editor.assets",
                               error.what());
        }
    }

    if (!content.preview)
    {
        content.preview = std::make_shared<streaming::catalog_streamer>(
            workers, catalog, streaming::storage_mount{}, streaming::streamer_limits{}, memory,
            sinks);
    }

    return content;
}

/// @brief Keep graphics smoke tests independent of authored document reads.
document_storage launch_document_storage(const launch_options& options,
                                         const application::project_descriptor* project,
                                         jobs::job_system& workers,
                                         const diagnostics::services& sinks)
{
    auto storage = project ? make_project_document_storage(*project, workers, sinks)
                           : make_document_storage(workers, sinks);
    if (options.smoke)
    {
        storage.read = [](const auto&) -> std::optional<ui_content::document>
        {
            return {};
        };
    }

    return storage;
}

/// @brief Borrow project services for the lifetime of the editor's Ribbon callbacks.
struct project_action_context
{
    const application::project_descriptor* project; ///< Active descriptor, if present.
    asset_repository* repository;                   ///< Saved project asset catalog.
    editor_flow::persistence* flow;                 ///< Current Flow Manager document.
    document_workspace& workspace;                  ///< Open document owners.
    const std::filesystem::path& asset_root;        ///< Source root for project palette lookup.
    jobs::job_system& workers;                      ///< Editor's application worker pool.
    const diagnostics::services& sinks;             ///< Project operation diagnostics.
    bool warp; ///< Preserve software rendering when opening another editor.
};

#ifdef ATLAS_NATIVE_PROJECT_PACKAGING
/// @brief Expose durable project configuration to the Settings form.
project_settings_actions make_project_settings_actions(const project_action_context& context)
{
    project_settings_actions settings_actions;
    settings_actions.load = [context]
    {
        project_settings_data settings{load_project_package_settings(*context.project), {}};
        if (context.flow)
        {
            settings.flows.emplace_back(assets::asset_id{}, "Current Flow Manager graph");
        }

        const auto catalog = context.repository->snapshot();
        for (const auto& record : catalog.document().records)
        {
            if (record.reference.type == assets::asset_type::flow)
            {
                settings.flows.emplace_back(record.reference.id, record.source.path);
            }
        }

        if (settings.flows.size() == 1)
        {
            settings.values.launch.flow = settings.flows.front().first;
        }

        return settings;
    };
    settings_actions.save = [context](const auto& settings)
    {
        save_project_package_settings(*context.project, settings);
    };
    settings_actions.encryption = [context]
    {
        edit_project_bundle_settings(*context.project,
                                     context.repository->snapshot().document().space);
    };
    return settings_actions;
}

/// @brief Capture the current graph and palette on their authoring owner.
project_package_sources capture_project_build(const project_action_context& context,
                                              assets::asset_id flow)
{
    project_package_sources sources;
    if (context.flow && !flow.local)
    {
        const auto candidate = context.flow->edit().compile();
        if (!candidate.conditions().empty())
        {
            throw std::invalid_argument(
                "Building callable Flow conditions requires a runtime callable registry");
        }

        sources.flow = candidate.xml();
    }

    const auto palette = context.workspace.active_id()
                             ? context.workspace.active().palette_context()->snapshot()
                             : restore_project_palette(*context.repository, context.asset_root,
                                                       context.workers, context.sinks);
    sources.palette = ui_content::write_palette_xml(*palette);
    return sources;
}

/// @brief Bind the two Ribbon tools to the same snapshot and async worker boundary.
void bind_project_build_tools(project_actions& projects, const project_action_context& context)
{
    const auto build =
        [context, save = projects.save, load = projects.settings.load](auto operation)
    {
        save();
        auto settings = load().values;
        auto sources = capture_project_build(context, settings.launch.flow);
        return std::async(
            std::launch::async,
            [project = std::make_shared<const application::project_descriptor>(*context.project),
             settings = std::move(settings), sources = std::move(sources), operation]
            {
                return operation(*project, settings, sources);
            });
    };
    projects.cook = [build](bool incremental)
    {
        return build(
            [incremental](const auto& project, const auto& settings, const auto& sources)
            {
                return cook_project_content(project, settings, sources, incremental);
            });
    };
    projects.package = [build](bool incremental)
    {
        return build(
            [incremental](const auto& project, const auto& settings, const auto& sources)
            {
                return export_project_package(project, settings, sources, incremental);
            });
    };
}
#endif

/// @brief Bind project operations without transferring ownership out of the editor host.
project_actions make_project_actions(const project_action_context& context)
{
    project_actions projects;
    projects.create = [context](const std::filesystem::path& folder)
    {
        open_project_window(create_editor_project(folder, context.workers, context.sinks),
                            context.warp);
    };
    projects.open = [context]
    {
        if (const auto descriptor = choose_project_descriptor())
        {
            if (!context.project ||
                !std::filesystem::equivalent(context.project->root(), descriptor->parent_path()))
            {
                open_project_window(*descriptor, context.warp);
            }
        }
    };
    if (context.project)
    {
        projects.save = [context]
        {
            if (context.flow && context.flow->recovery_pending())
            {
                throw std::logic_error("Resolve flow recovery before saving the project");
            }

            context.workspace.save_all();
            if (context.flow && context.flow->edit().dirty() && !context.flow->pristine_creation())
            {
                context.flow->save();
            }
        };
    }

#ifdef ATLAS_NATIVE_PROJECT_PACKAGING
    if (context.project && context.repository)
    {
        projects.settings = make_project_settings_actions(context);
        bind_project_build_tools(projects, context);
    }
#endif

    return projects;
}

/// @brief Mount the editor's preview catalog and compose one application-owned worker pool.
ui_content::construction preview_options(streaming::catalog_streamer& storage,
                                         std::shared_ptr<std::pmr::memory_resource> memory,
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
    void operator()(std::string_view bytes) const
    {
        std::filesystem::create_directories(path.parent_path());
        write_editor_source(path, bytes);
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

    try
    {
        auto path = editor_preferences_path().parent_path() / "workspace.yaml";
        const auto bytes = document_exists(path) ? read_editor_source(path, jobs, sinks) : "";
        view.enable_workspace_shell(bytes, workspace_preferences_writer{std::move(path)});
    }
    catch (const std::exception& error)
    {
        diagnostics::write(sinks, diagnostics::log_level::warning, "editor.workspace",
                           error.what());
        view.enable_workspace_shell();
    }
}

/// @brief Open each launch target using the explicitly selected recovery policy.
void open_launch_documents(document_workspace& workspace, const launch_options& options)
{
    for (const auto& file : options.files)
    {
        const auto absolute = std::filesystem::absolute(file);
        if (options.recover)
        {
            (void)workspace.open_recovery(absolute);
        }
        else
        {
            (void)workspace.open(absolute);
        }
    }
}

/// @brief Mount the editor's preview catalog and compose one application-owned worker pool.
void run(const launch_options& options, const application::project_descriptor* project,
         const diagnostics::services& sinks)
{
    const auto memory = memory::make_resource();
    jobs::job_system_options policy;
    policy.worker_count = std::clamp(std::thread::hardware_concurrency(), 1U, 4U);
    policy.scratch.upstream = memory.get();
    jobs::job_system workers{policy};
    auto [asset_root, repository, preview_sources] =
        open_editor_assets(options, project, workers, memory, sinks);

    auto storage = launch_document_storage(options, project, workers, sinks);
    const auto colors = repository
                            ? restore_project_palette(*repository, asset_root, workers, sinks)
                            : default_project_palette();
    document_workspace workspace{preview_options(*preview_sources, memory, sinks, colors),
                                 std::move(storage)};
    open_launch_documents(workspace, options);

    const auto path = workspace.path();
    const tool_registry tools{{installed_tools_root(), options.smoke || project
                                                           ? std::filesystem::path{}
                                                           : path.parent_path() / "editor_tools"},
                              workers,
                              sinks};
    std::unique_ptr<editor_flow::persistence> flow;
    if (!options.smoke)
    {
        flow = open_flow_document(
            std::filesystem::absolute(options.flow.empty() ? path.parent_path() / "atlas-flow.xml"
                                                           : options.flow),
            workers, sinks, options.recover_flow, project);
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
        view.bind_flow_preview(preview_sources, memory);
    }

    if (options.flow_actions && repository)
    {
        load_flow_module(view, *options.flow_actions, repository->snapshot(), *preview_sources);
    }

    view.bind_project_actions(
        make_project_actions({project, repository.get(), flow.get(), workspace, asset_root, workers,
                              sinks, options.warp}));
    open_workspace_preferences(view, options, workers, sinks);
    present_editor(view, workers, options, sinks);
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
    try
    {
        auto options = parse_options(argc, argv);
        if (options.help)
        {
            (void)log->write(
                diagnostics::log_level::info, "editor",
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
        }

        resolve_launch_paths(options, project ? &*project : nullptr);
        run(options, project ? &*project : nullptr, {log, {}});
        return 0;
    }
    catch (const std::exception& error)
    {
        (void)log->write(diagnostics::log_level::error, "editor", error.what());
        return 1;
    }
}
} // namespace atlas::editor
