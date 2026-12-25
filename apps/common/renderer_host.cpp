/** @file @brief Main-owned window messages and application-owned persistent render coordination. */
#include "renderer_host.hpp"
#include "accessibility_window.hpp"
#include "graphics_handler.hpp"
#include "input_adapter.hpp"
#include "package_launch.hpp"
#include "project_assets.hpp"
#include "project_flow_view.hpp"
#include "project_view.hpp"
#include "ui_demo.hpp"
#include <algorithm>
#include <atlas/application/bundle_settings.hpp>
#include <atlas/application/runtime_literal.hpp>
#include <atlas/memory/memory_resource.hpp>
#include <atlas/streaming/bootstrap.hpp>
#include <atlas/ui_content/palette.hpp>
#include <string_view>
#include <thread>

namespace atlas::application
{
namespace
{
/// @brief Startup options shared by graphics and project launch.
struct renderer_options
{
    bool smoke = false;             ///< Exit after presenting the smoke frames.
    bool warp = false;              ///< Select software rendering.
    bool help = false;              ///< Print supported arguments.
    std::filesystem::path project;  ///< Explicit external descriptor path.
    std::filesystem::path manifest; ///< Explicit packaged asset manifest.
    std::optional<assets::namespace_id>
        encrypted_project;                ///< Trusted namespace for encrypted launch.
    std::string_view startup;             ///< Startup UI identity for a generic executable.
    std::optional<assets::asset_id> flow; ///< Startup graph identity.
    std::filesystem::path profile;        ///< Explicit trace output for instrumented builds.
};

/// @brief A named startup option takes one nonempty argument.
std::string_view option_value(int& index, int argc, char** argv, bool already_set)
{
    std::string_view value = index + 1 < argc ? argv[index + 1] : "";
    if (already_set || value.empty() || value.starts_with("--"))
    {
        throw std::invalid_argument(std::string{argv[index]} +
                                    ATLAS_RUNTIME_LITERAL(" requires one argument"));
    }

    ++index;
    return value;
}

/// @brief Parse the graphics flags and validate project selection.
renderer_options parse_renderer_options(int argc, char** argv, std::string_view startup_ui)
{
    renderer_options options;
    options.startup = startup_ui;
    for (int index = 1; index < argc; ++index)
    {
        const std::string_view argument = argv[index];
        if (argument == "--graphics-smoke-test" || argument == "--smoke-test")
        {
            options.smoke = true;
        }
        else if (argument == "--warp")
        {
            options.warp = true;
        }
        else if (argument == "--help")
        {
            options.help = true;
        }
        else if (argument == "--project")
        {
            options.project = option_value(index, argc, argv, !options.project.empty());
        }
        else if (argument == "--bundle")
        {
            options.manifest = option_value(index, argc, argv, !options.manifest.empty());
        }
        else if (argument == "--encrypted-project")
        {
            options.encrypted_project = assets::parse_namespace(
                option_value(index, argc, argv, options.encrypted_project.has_value()));
        }
        else if (argument == "--startup-ui")
        {
            options.startup = option_value(index, argc, argv, !options.startup.empty());
        }
        else if (argument == "--startup-flow")
        {
            options.flow =
                assets::parse_id(option_value(index, argc, argv, options.flow.has_value()));
        }
        else if (argument == "--profile-output" && diagnostics::instrumentation_enabled)
        {
            options.profile = option_value(index, argc, argv, !options.profile.empty());
        }
        else
        {
            throw std::invalid_argument(
                ATLAS_RUNTIME_LITERAL("Unknown graphics argument; use --help"));
        }
    }

    if (!options.project.empty() && !options.manifest.empty())
    {
        throw std::invalid_argument(ATLAS_RUNTIME_LITERAL("Select one of --project and --bundle"));
    }

    if (options.encrypted_project && options.manifest.empty())
    {
        throw std::invalid_argument(ATLAS_RUNTIME_LITERAL("--encrypted-project requires --bundle"));
    }

    if (options.flow && (!options.startup.empty() || options.manifest.empty()))
    {
        throw std::invalid_argument(ATLAS_RUNTIME_LITERAL("--startup-flow selects a bundled Flow"));
    }

    if (!options.help && !options.manifest.empty() && options.startup.empty() && !options.flow)
    {
        throw std::invalid_argument(
            ATLAS_RUNTIME_LITERAL("--bundle requires --startup-flow or --startup-ui"));
    }

    return options;
}

/// @brief Choose the explicit runtime package or a development project catalog.
std::unique_ptr<streaming::catalog_streamer>
mount_runtime_project(const renderer_options& launch, jobs::job_system& workers,
                      const std::shared_ptr<std::pmr::memory_resource>& memory,
                      const diagnostics::services& sinks)
{
    if (!launch.manifest.empty())
    {
        const auto manifest = std::filesystem::absolute(launch.manifest);
        streaming::bundle_mount package{manifest.parent_path(), manifest.filename()};
        if (launch.encrypted_project)
        {
            package.expected_space = launch.encrypted_project;
            package.require_encryption = true;
            package.keys = project_bundle_keys(*launch.encrypted_project);
        }

        return std::make_unique<streaming::catalog_streamer>(
            workers, package, streaming::streamer_limits{}, memory, sinks);
    }

    if (launch.project.empty())
    {
        return {};
    }

    const auto project = load_project_descriptor(launch.project);
    const auto catalog = read_project_catalog(project, workers, sinks);
    return std::make_unique<streaming::catalog_streamer>(
        workers, catalog, prepare_project_mount(project, catalog, sinks),
        streaming::streamer_limits{}, memory, sinks);
}

/// @brief Publish only a complete owner snapshot after successful input processing.
bool submit_runtime_frame(auto& ui, game_frames::loop& loop, std::uint64_t& next_id,
                          const window::window_state& state, const input::event_batch& input,
                          accessibility_window& accessible, std::uint64_t& focus_owner);

/// @brief Keep dispatching window messages during full queues, initialization and render teardown.
template <typename View>
bool run_frames(window::window& target, game_frames::loop& loop, bool smoke,
                const presentation_feedback& presented, const diagnostics::services& destinations,
                View& ui)
{
    accessibility_window accessible{target, destinations};
    std::uint64_t focus_owner = 0;
    bool failed = false;
    const auto pump = [&]
    {
        if (!target.poll_events().error.ok() || !target.wait_for_events(1).ok())
        {
            failed = true;
        }
    };
    try
    {
        std::uint64_t next_id = 1;
        const auto started = std::chrono::steady_clock::now();
        while (!loop.finished())
        {
            const auto state = target.poll_events();
            if (!state.error.ok() || state.close_requested ||
                (smoke && presented.presented.load(std::memory_order_relaxed) >= 3))
            {
                failed = !state.error.ok();
                break;
            }

            const auto native_input = target.take_input();
            if (!native_input.has_value())
            {
                failed = true;
                break;
            }

            if (native_input.value_if()->overflow)
            {
                diagnostics::write(
                    destinations, diagnostics::log_level::warning, "application.input",
                    ATLAS_RUNTIME_LITERAL("native input overflow; logical ownership reset"));
            }

            if (!submit_runtime_frame(ui, loop, next_id, state, *native_input.value_if(),
                                      accessible, focus_owner))
            {
                failed = true;
                break;
            }

            const bool inactive =
                state.minimized || presented.result.load(std::memory_order_relaxed) ==
                                       renderer::frame_result::occluded;
            if (!target.wait_for_events(inactive ? 16U : 1U).ok())
            {
                failed = true;
                break;
            }

            if (smoke && std::chrono::steady_clock::now() - started > std::chrono::seconds{10})
            {
                throw std::runtime_error(
                    ATLAS_RUNTIME_LITERAL("threaded graphics smoke test timed out"));
            }
        }

        loop.stop_and_join(pump);
        ui.shutdown();
        return !failed;
    }
    catch (...)
    {
        const auto original = std::current_exception();
        try
        {
            loop.stop_and_join(pump);
        }
        catch (...)
        {
            diagnostics::write(
                destinations, diagnostics::log_level::error, "render_host",
                ATLAS_RUNTIME_LITERAL(
                    "Render cleanup also failed; preserving the original exception"));
        }

        try
        {
            ui.shutdown();
        }
        catch (...)
        {
            diagnostics::write(
                destinations, diagnostics::log_level::error, "application.input",
                ATLAS_RUNTIME_LITERAL("UI cleanup also failed; preserving the original exception"));
        }

        std::rethrow_exception(original);
    }
}

/// @brief Print the runtime launcher options without exposing the text in shipping images.
void print_graphics_help(diagnostics::logger& log)
{
    (void)log.write(
        diagnostics::log_level::info, "application",
        ATLAS_RUNTIME_LITERAL("Options: --project <atlas.project.yaml> or --bundle <manifest>, "
                              "--encrypted-project <namespace>, "
                              "--startup-flow <asset ID> or --startup-ui <asset ID>, "
                              "--warp, --smoke-test, --graphics-smoke-test"));
}

/// @brief Keep the render coordinator alive for one main-thread UI owner.
bool present_runtime_view(const renderer_options& launch, jobs::job_system& workers,
                          const std::shared_ptr<std::pmr::memory_resource>& memory,
                          const diagnostics::services& sinks, auto& ui, std::string title,
                          bool require_image)
{
    const auto smoke = launch.smoke;
    window::window target{{std::move(title), 960, 540, !smoke}};
    if (!target.valid())
    {
        ui.shutdown();
        return false;
    }

    const auto lease = target.share_presentation();
    presentation_feedback presented;
    game_frames::loop loop{[&]
                           {
                               return std::make_unique<graphics_handler>(
                                   workers, lease, smoke || launch.warp, memory, sinks, presented,
                                   require_image);
                           },
                           {},
                           sinks};
    return run_frames(target, loop, smoke, presented, sinks, ui);
}

/// @brief Presentation metadata supplied by a package or defaulted by the launcher.
struct packaged_view
{
    std::string title = ATLAS_RUNTIME_LITERAL("Atlas Project"); ///< Window caption.
    std::optional<assets::asset_id> palette;                    ///< Optional bundled palette.
};

/// @brief Respect explicit launch arguments and discover packages beside the executable.
packaged_view resolve_package_launch(renderer_options& launch,
                                     const std::filesystem::path& directory)
{
    const auto file = directory / package_launch_file;
    if (!launch.project.empty() || !launch.manifest.empty() || !launch.startup.empty() ||
        !std::filesystem::exists(file))
    {
        return {};
    }

    const auto metadata = read_package_launch(file);
    launch.flow = metadata.flow;
    launch.manifest = directory / "content" / "manifest.atlas";
    if (metadata.encrypted)
    {
        launch.encrypted_project = metadata.flow.space;
    }

    return {metadata.name, metadata.palette};
}

/// @brief Present the Flow with its selected project palette before releasing the mount.
void render_packaged_flow(assets::asset_id flow, const packaged_view& package,
                          ui_content::construction context, const jobs::job_dispatcher& dispatcher,
                          const auto& present)
{
    if (package.palette)
    {
        auto colors =
            ui_content::load_palette({*package.palette, assets::asset_type::palette}, context);
        context.palette =
            std::make_shared<ui::palette_context>(std::move(colors.value), context.diagnostics);
    }

    project_flow_view ui{{flow, assets::asset_type::flow}, context, dispatcher};
    present(ui, package.title, false);
}

/// @brief Flush the optional trace once the renderer and project streamer have drained.
void write_profile(const std::filesystem::path& path, const diagnostics::services& sinks)
{
    if (!sinks.profile)
    {
        return;
    }

    if (!streaming::export_profile(path, *sinks.profile).has_value())
    {
        throw std::runtime_error("Cannot write runtime profiling trace");
    }
}

/// @brief Present the built-in renderer demonstration when no startup asset was selected.
void render_demo(application_kind kind, const std::filesystem::path& directory,
                 jobs::job_system& workers,
                 const std::shared_ptr<std::pmr::memory_resource>& memory,
                 const diagnostics::services& sinks, const auto& present)
{
    const auto content_root = directory / "content";
    streaming::asset_streamer streamer{
        workers,
        {{"renderer.checker", streaming::loose_file_asset{content_root / "checker.bmp"}}},
        {},
        memory,
        sinks};
    ui_images::image_cache images{
        streamer, renderer_content::make_image_decoder(), {}, memory, sinks};
    const auto image = images.request({"renderer.checker", 0, ATLAS_DEMO_IMAGE_SIZE});
    ui_demo ui{workers.dispatcher(), memory, sinks, images, image};
    present(ui,
            kind == application_kind::game ? ATLAS_RUNTIME_LITERAL("Atlas Game")
                                           : ATLAS_RUNTIME_LITERAL("Atlas Editor"),
            true);
    streamer.shutdown();
}

/// @brief Publish only a complete owner snapshot after successful input processing.
bool submit_runtime_frame(auto& ui, game_frames::loop& loop, std::uint64_t& next_id,
                          const window::window_state& state, const input::event_batch& input,
                          accessibility_window& accessible, std::uint64_t& focus_owner)
{
    ui::accessibility_frame semantics{*accessible.source(), accessible.coordinates(false),
                                      focus_owner};
    auto packet = ui.snapshot(state, input.values(), &semantics);
    if constexpr (requires { ui.input_failure(); })
    {
        if (ui.input_failure() != input::input_status::ok)
        {
            return false;
        }
    }

    if (state.minimized)
    {
        semantics.clear();
    }

    semantics.publish();
    focus_owner = semantics.focus_owner();
    accessible.notify();
    if (packet && loop.try_submit({next_id, state, std::move(packet)}))
    {
        ++next_id;
    }

    return true;
}
} // namespace

/// @brief Compose the single application pool and window before starting the dedicated GPU owner.
int run_renderer_host(application_kind kind, int argc, char** argv, std::string_view startup_ui)
{
    auto log = std::make_shared<diagnostics::logger>();
    renderer_options launch;
    try
    {
        launch = parse_renderer_options(argc, argv, startup_ui);
    }
    catch (const std::invalid_argument& error)
    {
        (void)log->write(diagnostics::log_level::error, "application", error.what());
        return 2;
    }

    if (launch.help)
    {
        print_graphics_help(*log);
        return 0;
    }

    try
    {
        const auto memory = memory::make_resource();
        const auto directory = game_directory(argv[0]);
        const auto package = resolve_package_launch(launch, directory);

        if (!launch.flow && startup_ui.empty() && argc == 2 &&
            std::string_view{argv[1]} == "--smoke-test")
        {
            return run_application(kind, argc, argv);
        }

        diagnostics::services sinks;
#ifndef ATLAS_SHIPPING_RUNTIME
        sinks.log = log;
        if (!launch.profile.empty())
        {
            sinks.profile = std::make_shared<diagnostics::profiler>();
        }
#endif
        jobs::job_system_options options;
        options.worker_count = std::clamp(std::thread::hardware_concurrency(), 1U, 4U);
        options.scratch.upstream = memory.get();
        jobs::job_system workers{options};
        if (!launch.startup.empty() && launch.project.empty() && launch.manifest.empty())
        {
            launch.project = ATLAS_RUNTIME_LITERAL("atlas.project.yaml");
        }

        const auto project = mount_runtime_project(launch, workers, memory, sinks);
        int exit_code = 0;
        const auto present = [&](auto& ui, std::string title, bool require_image)
        {
            if (!present_runtime_view(launch, workers, memory, sinks, ui, std::move(title),
                                      require_image))
            {
                (void)log->write(
                    diagnostics::log_level::error, "renderer",
                    ATLAS_RUNTIME_LITERAL("Runtime window creation or event processing failed"));
                exit_code = 1;
            }
        };
        if (launch.flow)
        {
            render_packaged_flow(*launch.flow, package,
                                 {.storage = *project, .memory = memory, .diagnostics = sinks},
                                 workers.dispatcher(), present);
            project->shutdown();
            write_profile(launch.profile, sinks);
            return exit_code;
        }

        if (!launch.startup.empty())
        {
            {
                project_view ui{{assets::parse_id(launch.startup), assets::asset_type::ui},
                                *project,
                                workers.dispatcher(),
                                memory,
                                sinks};
                present(ui, ATLAS_RUNTIME_LITERAL("Atlas Project"), false);
            }

            project->shutdown();
            return exit_code;
        }

        render_demo(kind, directory, workers, memory, sinks, present);
        if (project)
        {
            project->shutdown();
        }

        return exit_code;
    }
    catch (const std::exception& error)
    {
        (void)log->write(diagnostics::log_level::error, "renderer", error.what());
        return 1;
    }
}
} // namespace atlas::application
