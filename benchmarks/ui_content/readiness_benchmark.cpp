/** @file @brief Measured UI owner frames with an exact sequential reference. */
#include "../consumer_support/stream_load.hpp"
#include "readiness_measurement.hpp"
#include <algorithm>
#include <atlas/diagnostics/instrumentation.hpp>
#include <cmath>
#include <cstdio>
#include <iostream>

namespace atlas::ui_content::readiness
{
namespace
{
constexpr std::size_t warmups = 5; ///< Unretained frames per policy.

/// @brief Stable asset identity and one real, in-memory streamer mount for all scenarios.
struct fixture
{
    assets::asset_ref source{{assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23"), 1},
                             assets::asset_type::material}; ///< Shared shape template.
    assets::asset_ref model{{source.id.space, 2}, assets::asset_type::view_model}; ///< Frame state.
    assets::asset_ref script{{source.id.space, 3}, assets::asset_type::script}; ///< UI dispatcher.
    jobs::job_system pool;             ///< Selected worker count; outlives mount and all frames.
    streaming::catalog_streamer mount; ///< Typed material source for private compositions.

    /// @brief Build a typed source without adding permanent assets to either application.
    explicit fixture(std::size_t workers) : pool{workers}, mount{make_mount()}
    {
    }

    /// @brief Use one canonical rounded shape shared by all painted rows.
    static std::string material()
    {
        material_template shape;
        shape.defaults.kind = ui::material_kind::shape;
        shape.defaults.radius = {0.2F, 0.2F, 0.2F, 0.2F};
        return write_material_xml(shape);
    }

    /// @brief Supply typed material, ViewModel and Lua bytes through the streamer boundary.
    streaming::catalog_streamer make_mount()
    {
        assets::catalog_document catalog{source.id.space, 4};
        streaming::storage_mount backing;
        const auto add = [&](assets::asset_ref ref, const std::string& file, std::string_view bytes)
        {
            catalog.records.push_back({ref, {"readiness", file}, 1, bytes.size()});
            backing.sources.emplace(
                file, streaming::memory_asset{std::make_shared<const streaming::asset_bytes>(
                          bytes.begin(), bytes.end())});
            backing.routes.push_back({ref, 1, file, 0});
        };
        add(source, "shape.xml", material());
        add(model, "frame.xml",
            "<ViewModel version='1' name='frame'><Fields>"
            "<Field name='ticks' type='integer' value='0'/></Fields></ViewModel>");
        add(script, "frame.lua",
            "local ticks = model.field('ticks'); "
            "return {tick=function() model.add_integer(ticks,1) end}");
        return {pool, assets::catalog::compile(std::move(catalog)), std::move(backing)};
    }
};

/// @brief Emit tails and observed scheduling maxima without imposing timing assertions in CI.
void report(std::string_view name, std::span<const sample> samples)
{
    std::vector<double> times;
    std::size_t arranged = 0;
    std::size_t layout_jobs = 0;
    std::size_t paint_jobs = 0;
    for (const auto value : samples)
    {
        times.push_back(value.us);
        arranged = std::max(arranged, value.arranged);
        layout_jobs = std::max(layout_jobs, value.layout_jobs);
        paint_jobs = std::max(paint_jobs, value.paint_jobs);
    }

    std::ranges::sort(times);
    const auto percentile = [&](double fraction)
    {
        return times.at(static_cast<std::size_t>(std::ceil(fraction * double(times.size()))) - 1);
    };
    std::cout << name << " p50_us=" << percentile(0.50) << " p95_us=" << percentile(0.95)
              << " p99_us=" << percentile(0.99) << " max_arranged=" << arranged
              << " max_layout_jobs=" << layout_jobs << " max_paint_jobs=" << paint_jobs << '\n';
    for (std::size_t index = 0; index < samples.size(); ++index)
    {
        const auto& value = samples[index];
        std::cout << "sample policy=" << name << " index=" << index << " us=" << value.us
                  << " dispatch_us=" << value.dispatch << " layout_us=" << value.layout
                  << " paint_us=" << value.paint << '\n';
    }
}

using fixture_result = result<document, std::string>; ///< Only a verified view enters timing.

/// @brief Exercise both native and serialized authoring before any policy starts a frame.
fixture_result reopen(const document& authored, const diagnostics::services& sinks)
{
    const auto native = fixture_links("authored view", check_document_links(authored));
    if (const auto* error = native.error_if())
    {
        return fixture_result::failure(std::string{*error});
    }

    const auto xml = write_xml(authored, sinks);
    auto source = parse_xml({xml}, sinks);
    const auto parsed = fixture_links("reopened XML", check_document_links(source));
    if (const auto* error = parsed.error_if())
    {
        return fixture_result::failure(std::string{*error});
    }

    if (write_xml(source) != xml)
    {
        return fixture_result::failure(std::string{"Readiness authoring round-trip mismatch"});
    }

    return fixture_result::success(std::move(source));
}

/// @brief Alternate policy order and check every complete frame.
benchmark_status run(fixture& assets, scenario shape, std::size_t count,
                     const diagnostics::services& sinks, bool loaded)
{
    const diagnostics::operation_scope scope{sinks, {shape.name, "readiness"}};
    const auto authored = make_document(
        shape, {.material = assets.source, .model = assets.model, .script = assets.script});
    const auto verified = reopen(authored, sinks);
    if (const auto* error = verified.error_if())
    {
        return benchmark_status::failure(std::string{*error});
    }

    const auto& source = *verified.value_if();
    const construction options{.storage = assets.mount, .diagnostics = sinks};
    const auto workers = assets.pool.dispatcher();
    policy serial{source, options, workers, shape.change, configurations[0]};
    policy parallel{source, options, workers, shape.change, configurations[1]};
    policy single{source, options, workers, shape.change, configurations[2]};
    std::array<std::vector<sample>, configurations.size()> samples;
    const std::array policies{&serial, &parallel, &single};
    const auto traffic =
        loaded ? std::make_unique<atlas::benchmarks::stream_load>(assets.pool) : nullptr;
    for (std::size_t frame = 0; frame < count + warmups; ++frame)
    {
        for (std::size_t step = 0; step < policies.size(); ++step)
        {
            const auto index = (frame + step) % policies.size();
            const auto value = policies.at(index)->frame(frame);
            if (const auto* error = value.error_if())
            {
                return benchmark_status::failure(
                    std::format("{} frame {}: {}", configurations.at(index).name, frame, *error));
            }

            if (frame >= warmups)
            {
                samples.at(index).push_back(*value.value_if());
            }
        }

        for (std::size_t index = 0; index < policies.size(); ++index)
        {
            const auto parity = policies.at(index)->check(serial, frame + 1);
            if (const auto* error = parity.error_if())
            {
                return benchmark_status::failure(
                    std::format("{} frame {}: {}", configurations.at(index).name, frame, *error));
            }
        }
    }

    if (traffic)
    {
        const auto stats = traffic->finish();
        std::cout << "stream_load reads=" << traffic->completed()
                  << " bytes_per_read=262144 peak_resident=" << stats.peak_resident_bytes
                  << " resident_after=" << stats.resident_bytes << '\n';
        std::cout << "urgent samples=" << traffic->completed()
                  << " p50_us=" << traffic->urgent_us(.5) << " p95_us=" << traffic->urgent_us(.95)
                  << " p99_us=" << traffic->urgent_us(.99) << '\n';
    }

    if (!sinks.profile || count == 100)
    {
        std::cout << shape.name << " nodes=" << source.elements.size() << '\n';
        for (std::size_t index = 0; index < samples.size(); ++index)
        {
            report(configurations.at(index).name, samples.at(index));
        }

        if (!sinks.profile)
        {
            for (const auto config : configurations)
            {
                if (auto checked = census(source, options, workers, shape.change, config);
                    !checked.has_value())
                {
                    return checked;
                }
            }
        }
    }

    return benchmark_status::success();
}

/// @brief Validate the invocation before allocating workers or creating a profiler.
benchmark_status check_mode(std::string_view mode, int argc, bool one_worker)
{
    if (argc > 3 || (argc == 3 && !one_worker) ||
        (argc >= 2 && mode != "--smoke" && mode != "--trace" && mode != "--load" &&
         mode != "--load-smoke" && mode != "--profile" && mode != "--workers=1"))
    {
        return benchmark_status::failure(std::string{
            "use --smoke, --trace, --profile, --load or --load-smoke; optional --workers=1"});
    }

    if constexpr (!diagnostics::instrumentation_enabled)
    {
        if (mode == "--trace" || mode == "--profile")
        {
            return benchmark_status::failure(
                std::string{"trace requires profiling instrumentation"});
        }
    }

    return benchmark_status::success();
}
} // namespace
} // namespace atlas::ui_content::readiness

/// @brief Run deterministic smoke, host measurements or a separate Chrome trace.
int main(int argc, char** argv)
{
    using namespace atlas::ui_content::readiness;
    try
    {
        const std::string_view mode = argc >= 2 ? argv[1] : "";
        const bool one_worker =
            mode == "--workers=1" || (argc == 3 && std::string_view{argv[2]} == "--workers=1");
        const auto invocation = check_mode(mode, argc, one_worker);
        if (const auto* error = invocation.error_if())
        {
            std::cerr << *error << '\n';
            return 1;
        }

        const bool trace = mode == "--trace";
        const bool profile = mode == "--profile";
        fixture assets{one_worker ? 1U : 4U};
        const auto capture = (trace || profile)
                                 ? std::make_shared<atlas::diagnostics::profiler>(
                                       atlas::diagnostics::profiling_options{
                                           true, 1048576, std::size_t{128} * 1024U * 1024U, 1})
                                 : nullptr;
        const atlas::diagnostics::services sinks{{}, capture};
        const bool full = mode.empty() || mode == "--load" || mode == "--workers=1" || profile;
        const bool loaded = mode == "--load" || mode == "--load-smoke";
        const std::size_t count = full ? 100 : 3;
        const std::size_t panels = full ? 24 : 4;
        const std::size_t rows = full ? 96 : 36;
        if (!trace)
        {
            std::cout << "compiler=" << ATLAS_READINESS_COMPILER
                      << " config=" << ATLAS_READINESS_BUILD << " samples=" << count
                      << " warmups=" << warmups << " workers=" << (one_worker ? 1 : 4)
                      << " viewport=1920x1080"
                      << " schema=2 stream_load=" << loaded
                      << " profiling_compiled=" << atlas::diagnostics::instrumentation_enabled
                      << " capture_enabled=" << profile
                      << " jobs_checker=" << assets.pool.sanitizer_report().enabled << '\n';
        }

        for (const auto shape : std::array{scenario{"idle_menu", 2, 12, update::idle},
                                           scenario{"idle_preview", panels, rows, update::idle},
                                           scenario{"resize_preview", panels, rows, update::resize},
                                           scenario{"shape_glow", panels, rows, update::material},
                                           scenario{"clipped_drawer", panels, rows, update::drawer},
                                           scenario{"layout_reflow", panels, rows, update::reflow}})
        {
            const auto status = run(assets, shape, count, sinks, loaded);
            if (const auto* error = status.error_if())
            {
                std::cerr << shape.name << ": " << *error << '\n';
                return 1;
            }

            if (profile)
            {
                const auto stats = capture->statistics();
                if (stats.dropped != 0 || stats.errors != 0)
                {
                    std::cerr << "consumer policy capture is incomplete\n";
                    return 1;
                }

                std::cout << "capture events=" << stats.recorded << " dropped=" << stats.dropped
                          << " errors=" << stats.errors << '\n';
                capture->clear();
            }
        }

        if (trace)
        {
            if (capture->statistics().dropped != 0 || capture->statistics().errors != 0)
            {
                std::cerr << "Readiness trace was incomplete\n";
                return 1;
            }

            return capture->write_chrome_trace(std::cout) ? 0 : 1;
        }

        return 0;
    }
    catch (const std::exception& error)
    {
        (void)std::fputs(error.what(), stderr);
        (void)std::fputc('\n', stderr);
        return 1;
    }
    catch (...)
    {
        (void)std::fputs("Unclassified UI readiness benchmark failure\n", stderr);
        return 1;
    }
}
