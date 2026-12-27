/** @file @brief Main-owned window messages and application-owned persistent render coordination. */
#include "renderer_host.hpp"
#include "accessibility_window.hpp"
#include "graphics_handler.hpp"
#include "input_adapter.hpp"
#include "package_launch.hpp"
#include "project_assets.hpp"
#include "project_flow_view.hpp"
#include "project_view.hpp"
#include "renderer_options.hpp"
#include "ui_demo.hpp"
#include <algorithm>
#include <atlas/application/bundle_settings.hpp>
#include <atlas/application/runtime_literal.hpp>
#include <atlas/memory/runtime_resource.hpp>
#include <atlas/render_host/guarded_handler.hpp>
#include <atlas/streaming/bootstrap.hpp>
#include <atlas/ui_content/palette.hpp>
#include <string_view>
#include <thread>

namespace atlas::application
{
namespace
{
/// @brief Decode the rejected option for the selected runtime profile.
std::string launch_diagnostic(launch_errc error)
{
    switch (error)
    {
        case launch_errc::missing_value:
            return ATLAS_RUNTIME_LITERAL(
                "Each named option requires one argument and may occur only once");
        case launch_errc::invalid_identity:
            return ATLAS_RUNTIME_LITERAL("Invalid startup identity");
        case launch_errc::conflicting_roots:
            return ATLAS_RUNTIME_LITERAL("Select one of --project and --bundle");
        case launch_errc::missing_manifest:
            return ATLAS_RUNTIME_LITERAL("--encrypted-project requires --bundle");
        case launch_errc::conflicting_startup:
            return ATLAS_RUNTIME_LITERAL("--startup-flow selects a bundled Flow");
        case launch_errc::missing_startup:
            return ATLAS_RUNTIME_LITERAL("--bundle requires --startup-flow or --startup-ui");
        case launch_errc::unknown_argument:
            break;
    }

    return ATLAS_RUNTIME_LITERAL("Unknown graphics argument; use --help");
}

/// @brief Choose the explicit runtime package or a development project catalog.
std::unique_ptr<streaming::catalog_streamer>
mount_runtime_project(const renderer_options& launch, jobs::job_system& workers,
                      const std::shared_ptr<memory::runtime_resource>& memory,
                      const diagnostics::services& sinks)
{
    if (!launch.manifest.empty())
    {
        std::error_code error;
        const auto manifest = std::filesystem::absolute(launch.manifest, error);
        if (error)
        {
            return {};
        }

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
    if (!project)
    {
        return {};
    }

    const auto catalog = read_project_catalog(*project, workers, sinks);
    if (!catalog)
    {
        return {};
    }

    auto mounted = prepare_project_mount(*project, *catalog, sinks);
    if (!mounted)
    {
        return {};
    }

    return std::make_unique<streaming::catalog_streamer>(
        workers, *catalog, std::move(*mounted), streaming::streamer_limits{}, memory, sinks);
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
    const auto pump = [&]() noexcept
    {
        if (!target.poll_events().error.ok() || !target.wait_for_events(1).ok())
        {
            failed = true;
        }
    };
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

        if (!submit_runtime_frame(ui, loop, next_id, state, *native_input.value_if(), accessible,
                                  focus_owner))
        {
            failed = true;
            break;
        }

        const bool inactive = state.minimized || presented.result.load(std::memory_order_relaxed) ==
                                                     renderer::frame_result::occluded;
        if (!target.wait_for_events(inactive ? 16U : 1U).ok())
        {
            failed = true;
            break;
        }

        if (smoke && std::chrono::steady_clock::now() - started > std::chrono::seconds{10})
        {
            diagnostics::write(destinations, diagnostics::log_level::error, "renderer",
                               ATLAS_RUNTIME_LITERAL("threaded graphics smoke test timed out"));
            failed = true;
            break;
        }
    }

    const auto result = loop.try_stop_and_join(pump);
    failed = !ui.shutdown() || failed;

    if (!result.has_value())
    {
        diagnostics::write(destinations, diagnostics::log_level::error, "render_host",
                           ATLAS_RUNTIME_LITERAL("Render lifecycle failed"));
        return false;
    }

    return !failed;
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
                          const std::shared_ptr<memory::runtime_resource>& memory,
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
    game_frames::loop loop{render_host::guarded_factory<game_frames>(
                               [&]
                               {
                                   auto created = std::make_unique<graphics_handler>(
                                       workers, lease, smoke || launch.warp, memory, sinks,
                                       presented, require_image);
                                   if (!created->ready())
                                   {
                                       created.reset();
                                   }

                                   return created;
                               }),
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
std::optional<packaged_view> resolve_package_launch(renderer_options& launch,
                                                    const std::filesystem::path& directory)
{
    const auto file = directory / package_launch_file;
    if (!launch.project.empty() || !launch.manifest.empty() || !launch.startup.empty())
    {
        return packaged_view{};
    }

    std::error_code error;
    const bool exists = std::filesystem::exists(file, error);
    if (error)
    {
        return std::nullopt;
    }

    if (!exists)
    {
        return packaged_view{};
    }

    const auto metadata = read_package_launch(file);
    if (!metadata)
    {
        return std::nullopt;
    }

    launch.flow = metadata->flow;
    launch.manifest = directory / "content" / "manifest.atlas";
    if (metadata->encrypted)
    {
        launch.encrypted_project = metadata->flow.space;
    }

    return packaged_view{metadata->name, metadata->palette};
}

/// @brief Present the Flow with its selected project palette before releasing the mount.
bool render_packaged_flow(assets::asset_id flow, const packaged_view& package,
                          ui_content::construction context, const jobs::job_dispatcher& dispatcher,
                          const auto& present)
{
    if (package.palette)
    {
        auto colors =
            ui_content::load_palette({*package.palette, assets::asset_type::palette}, context);
        if (!colors)
        {
            return false;
        }

        context.palette =
            std::make_shared<ui::palette_context>(std::move(colors->value), context.diagnostics);
    }

    project_flow_view ui{{flow, assets::asset_type::flow}, context, dispatcher};
    if (!ui.valid())
    {
        return false;
    }

    present(ui, package.title, false);
    return true;
}

/// @brief Flush the optional trace once the renderer and project streamer have drained.
bool write_profile(const std::filesystem::path& path, const diagnostics::services& sinks)
{
    return !sinks.profile || streaming::export_profile(path, *sinks.profile).has_value();
}

/// @brief Shipping hosts suppress logging and optional capture at composition time.
diagnostics::services runtime_diagnostics(const renderer_options& launch,
                                          const std::shared_ptr<diagnostics::logger>& log)
{
    diagnostics::services sinks;
#ifndef ATLAS_SHIPPING_RUNTIME
    sinks.log = log;
    if (!launch.profile.empty())
    {
        sinks.profile = std::make_shared<diagnostics::profiler>();
    }
#else
    (void)launch;
    (void)log;
#endif
    return sinks;
}

/// @brief Resolve the default project only for explicitly selected standalone views.
void select_default_project(renderer_options& launch)
{
    if (!launch.startup.empty() && launch.project.empty() && launch.manifest.empty())
    {
        launch.project = ATLAS_RUNTIME_LITERAL("atlas.project.yaml");
    }
}

/// @brief Present the built-in renderer demonstration when no startup asset was selected.
bool render_demo(application_kind kind, const std::filesystem::path& directory,
                 jobs::job_system& workers, const std::shared_ptr<memory::runtime_resource>& memory,
                 const diagnostics::services& sinks, const auto& present)
{
    const auto content_root = directory / "content";
    streaming::asset_streamer streamer{
        workers,
        {{"renderer.checker", streaming::loose_file_asset{content_root / "checker.bmp"}}},
        {},
        memory,
        sinks};
    if (!streamer.valid())
    {
        return false;
    }

    ui_images::image_cache images{
        streamer, renderer_content::make_image_decoder(), {}, memory, sinks};
    const auto image = images.request({"renderer.checker", 0, ATLAS_DEMO_IMAGE_SIZE});
    if (!image.has_value())
    {
        streamer.shutdown();
        return false;
    }

    ui_demo ui{workers.dispatcher(), memory, sinks, images, *image.value_if()};
    present(ui,
            kind == application_kind::game ? ATLAS_RUNTIME_LITERAL("Atlas Game")
                                           : ATLAS_RUNTIME_LITERAL("Atlas Editor"),
            true);
    return streamer.shutdown();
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

    if constexpr (requires { ui.valid(); })
    {
        if (!ui.valid())
        {
            return false;
        }
    }

    if (state.minimized)
    {
        semantics.clear();
    }

    if (!semantics.publish())
    {
        return false;
    }

    focus_owner = semantics.focus_owner();
    accessible.notify();
    if (packet && loop.try_submit({next_id, state, std::move(packet)}))
    {
        ++next_id;
    }

    return true;
}

/// @brief Own the shared pool and drain all mounted content before returning from presentation.
int run_graphics(application_kind kind, renderer_options& launch, const packaged_view& package,
                 const std::filesystem::path& directory,
                 const std::shared_ptr<diagnostics::logger>& log)
{
    const auto memory = memory::make_runtime_resource();
    const auto sinks = runtime_diagnostics(launch, log);
    jobs::job_system_options options;
    options.worker_count = std::clamp(std::thread::hardware_concurrency(), 1U, 4U);
    options.scratch.upstream = memory.get();
    jobs::job_system workers{options};
    if (!workers.initialization().has_value())
    {
        return 1;
    }

    select_default_project(launch);
    const auto project = mount_runtime_project(launch, workers, memory, sinks);
    if ((!launch.project.empty() || !launch.manifest.empty()) && (!project || !project->valid()))
    {
        return 1;
    }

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
        const auto rendered = render_packaged_flow(
            *launch.flow, package, {.storage = *project, .memory = memory, .diagnostics = sinks},
            workers.dispatcher(), present);
        const bool stopped = project->shutdown();
        if (!stopped || !rendered || !write_profile(launch.profile, sinks))
        {
            return 1;
        }

        return exit_code;
    }

    if (!launch.startup.empty())
    {
        {
            const auto startup = assets::try_parse_id(launch.startup);
            if (!startup.has_value())
            {
                project->shutdown();
                return 1;
            }

            project_view ui{{*startup.value_if(), assets::asset_type::ui},
                            *project,
                            workers.dispatcher(),
                            memory,
                            sinks};
            if (ui.valid())
            {
                present(ui, ATLAS_RUNTIME_LITERAL("Atlas Project"), false);
            }
            else
            {
                exit_code = 1;
            }
        }

        return project->shutdown() ? exit_code : 1;
    }

    if (!render_demo(kind, directory, workers, memory, sinks, present))
    {
        exit_code = 1;
    }

    if (project && !project->shutdown())
    {
        return 1;
    }

    return exit_code;
}
} // namespace

/// @brief Compose the single application pool and window before starting the dedicated GPU owner.
int run_renderer_host(application_kind kind, int argc, char** argv, std::string_view startup_ui)
{
    auto log = std::make_shared<diagnostics::logger>();
    if (argc < 1 || !argv || !argv[0])
    {
        return 2;
    }

    auto parsed =
        parse_renderer_options(std::span{argv + 1, static_cast<std::size_t>(argc - 1)}, startup_ui);
    if (const auto* error = parsed.error_if())
    {
        (void)log->write(diagnostics::log_level::error, "application", launch_diagnostic(*error));
        return 2;
    }

    auto& launch = *parsed.value_if();
    if (launch.help)
    {
        print_graphics_help(*log);
        return 0;
    }

    const auto directory = game_directory(argv[0]);
    if (!directory)
    {
        return 1;
    }

    const auto package = resolve_package_launch(launch, *directory);
    if (!package)
    {
        return 1;
    }

    if (!launch.flow && startup_ui.empty() && argc == 2 &&
        std::string_view{argv[1]} == "--smoke-test")
    {
        return run_application(kind, argc, argv);
    }

    return run_graphics(kind, launch, *package, *directory, log);
}
} // namespace atlas::application
