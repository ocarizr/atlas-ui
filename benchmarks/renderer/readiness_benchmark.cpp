/** @file @brief Manual loose-asset/job/render handoff measurements, never automatic FPS thresholds.
 */
#include "../consumer_support/probe_resource.hpp"
#include <algorithm>
#include <atlas/render_host/guarded_handler.hpp>
#include <atlas/renderer_content/gpu_content.hpp>
#include <atlas/renderer_content/loader.hpp>
#include <atlas/renderer_jobs/executor.hpp>
#include <cstdio>
#include <iostream>
#include <optional>

namespace
{
/// @brief Worker-owned samples read by main only after joined shutdown.
struct measurements
{
    std::vector<double> acquisition; ///< Coordinator round-trip including I/O, dispatch and WIC.
    std::vector<double> cpu;         ///< CPU validation/record/join/submission only.
    std::vector<double> gpu; ///< Actual fenced GPU pass intervals, excluding upload/present.
    atlas::streaming::streamer_statistics streaming{}; ///< IOCP/residency observations.
    std::string adapter;                               ///< Actual selected backend.
};

/// @brief Convert an explicit benchmark wall interval into microseconds.
double elapsed(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::micro>{std::chrono::steady_clock::now() - start}
        .count();
}

/// @brief Report distributions outside the timed workload; empty GPU samples remain unavailable.
double percentile(std::vector<double> samples, double fraction)
{
    std::sort(samples.begin(), samples.end());
    return samples[static_cast<std::size_t>(fraction * static_cast<double>(samples.size() - 1))];
}

/// @brief One render coordinator shares main's worker pool, streamer boundary and PMR owner.
class measured_handler final
{
  public:
    measured_handler(atlas::jobs::job_system& jobs, const std::filesystem::path& assets,
                     const std::shared_ptr<atlas::benchmarks::probe_resource>& memory,
                     const atlas::diagnostics::services& destinations, measurements& results)
        : streamer_(jobs, {{"image", atlas::streaming::loose_file_asset{assets / "checker.bmp"}}},
                    {}, memory, destinations),
          loader_(streamer_, atlas::renderer_content::make_image_decoder(), memory, destinations),
          recording_(jobs.dispatcher()), results_(results), destinations_(destinations)
    {
    } ///< Retain content loading on the render coordinator.

    /// @brief Return a complete handler only after graphics and upload admission.
    bool initialize(const atlas::window::presentation_target& target, bool warp,
                    const std::shared_ptr<std::pmr::memory_resource>& memory)
    {
        using namespace atlas::renderer;
        auto graphics = device::try_create(device_options(warp), memory, destinations_);
        if (!graphics.has_value())
        {
            return false;
        }

        graphics_ = std::move(*graphics.value_if());
        auto surface = presentation_surface::try_create(*graphics_, target, {2, false});
        if (!surface.has_value())
        {
            return false;
        }

        surface_ = std::move(*surface.value_if());
        auto resources = resource_store::try_create(*graphics_);
        if (!resources.has_value())
        {
            return false;
        }

        resources_ = std::move(*resources.value_if());
        auto passes = pass_renderer::try_create(*resources_);
        if (!passes.has_value())
        {
            return false;
        }

        passes_ = std::move(*passes.value_if());
        cache_.emplace(*passes_);
        const auto adapter = graphics_->try_info();
        if (!adapter.has_value())
        {
            return false;
        }

        results_.adapter = adapter.value_if()->adapter_name;
        const auto extent = target.state();
        const auto output = resources_->try_create_texture(
            {extent.width, extent.height, texture_role::color_target});
        if (!output.has_value())
        {
            return false;
        }

        output_ = *output.value_if();
        const std::array<atlas::renderer::vertex, 3> vertices{{{{-1, -1, 0}, {1, 1, 1, 1}, {0, 1}},
                                                               {{-1, 3, 0}, {1, 1, 1, 1}, {0, -1}},
                                                               {{3, -1, 0}, {1, 1, 1, 1}, {2, 1}}}};
        const auto geometry = resources_->try_create_buffer({sizeof(vertices)});
        if (!geometry.has_value())
        {
            return false;
        }

        geometry_ = *geometry.value_if();
        if (!resources_->try_upload(geometry_, std::as_bytes(std::span{vertices})).has_value())
        {
            return false;
        }

        atlas::renderer::pipeline_description pipeline;
        pipeline.program = atlas::renderer::shader_program::textured;
        const auto compiled = cache_->get(pipeline);
        if (!compiled.has_value())
        {
            return false;
        }

        pipeline_ = *compiled.value_if();
        return true;
    } ///< Compile once before timed samples and keep graphics lifetime on render.

    bool render(const atlas::render_host::frame_snapshot& frame)
    {
        const auto read_start = std::chrono::steady_clock::now();
        auto request = loader_.read_image({"image", 0, 70});
        auto decoded =
            request.get(); // Deliberate coordinator round-trip measurement, never a worker wait.
        if (!decoded.has_value())
        {
            return false;
        }

        auto image = std::move(*decoded.value_if());
        const double read_us = elapsed(read_start);
        auto upload =
            atlas::renderer_content::texture_upload::create(*resources_, image, destinations_);
        if (!upload.has_value())
        {
            return false;
        }

        if (!graphics_->try_wait_idle().has_value())
        {
            return false;
        }

        const auto binding = (*upload.value_if())->binding();
        if (!binding.has_value())
        {
            return false;
        }

        atlas::renderer::draw_packet draw;
        draw.pipeline = pipeline_;
        draw.vertices = geometry_;
        draw.texture = binding.value_if()->view;
        draw.vertex_count = 3;
        atlas::renderer::pass_description pass;
        pass.color.target = output_;
        pass.draws.assign(64, draw);
        const std::array descriptions{pass};
        const atlas::renderer::frame_plan plan{descriptions};
        const auto cpu_start = std::chrono::steady_clock::now();
        const auto done = passes_->try_submit(plan, recording_);
        const double cpu_us = elapsed(cpu_start);
        if (!done.has_value() || !resources_->try_wait(*done.value_if()).has_value() ||
            !passes_->try_collect().has_value())
        {
            return false;
        }

        const auto timing = passes_->try_gpu_timing();
        if (!timing.has_value())
        {
            return false;
        }

        const auto& gpu = *timing.value_if();
        if (!surface_->try_present(*resources_, output_).has_value() ||
            !graphics_->try_wait_idle().has_value())
        {
            return false;
        }

        if (frame.id > 16)
        {
            results_.acquisition.push_back(read_us);
            results_.cpu.push_back(cpu_us);
            if (gpu.completed_frames != 0)
            {
                results_.gpu.push_back(gpu.last_duration_us);
            }
        }

        return true;
    } ///< Sixteen warmups, sixty-four measurements; GPU waits are outside CPU submission timing.

    bool drain() noexcept
    {
        return graphics_->try_wait_idle().has_value() && passes_->try_collect().has_value();
    } ///< Finish GPU work independently of streamer teardown.

    void shutdown()
    {
        streamer_.shutdown();
        results_.streaming = streamer_.statistics();
    } ///< Snapshot observations only after all accepted work has drained.
  private:
    static atlas::renderer::device_options device_options(bool warp)
    {
        atlas::renderer::device_options policy;
        policy.debug = atlas::renderer::debug_validation::disabled;
        if (warp)
        {
            policy.adapter = atlas::renderer::adapter_preference::software;
        }

        return policy;
    } ///< Benchmark native validation separately from correctness suites.

    std::unique_ptr<atlas::renderer::device> graphics_; ///< Thread-affine GPU owner.
    std::unique_ptr<atlas::renderer::presentation_surface>
        surface_; ///< Main keeps the native window pumping.
    std::unique_ptr<atlas::renderer::resource_store>
        resources_; ///< Bounded resources and upload staging.
    std::unique_ptr<atlas::renderer::pass_renderer> passes_; ///< Generic ordered pass submission.
    atlas::streaming::asset_streamer streamer_;              ///< Sole loose-file boundary.
    atlas::renderer_content::content_loader loader_;         ///< Ready-job WIC preparation.
    atlas::renderer_jobs::executor recording_;               ///< Existing application pool.
    std::optional<atlas::renderer_content::pipeline_cache> cache_; ///< One device-local PSO.
    measurements& results_;                                        ///< Main observes after join.
    atlas::diagnostics::services destinations_;                    ///< Optional GPU/CPU capture.
    atlas::renderer::texture_handle output_;                       ///< Fixed 240x180 target.
    atlas::renderer::buffer_handle geometry_;                      ///< One full-screen triangle.
    atlas::renderer::pipeline_handle pipeline_; ///< Borrowed cache-owned pipeline.
};

/// @brief Publish timing distributions separately from lifecycle and memory counters.
void report(measurements& results)
{
    std::cout << "adapter=" << results.adapter
              << "; workers=4; draws=64; samples=" << results.cpu.size()
              << "; profiling=" << atlas::diagnostics::instrumentation_enabled
              << "; debug_layer=off\n";
    for (const auto& [name, samples] :
         {std::pair{"read_decode_us", &results.acquisition},
          std::pair{"cpu_submit_us", &results.cpu}, std::pair{"gpu_pass_us", &results.gpu}})
    {
        if (samples->empty())
        {
            std::cout << name << ",unavailable\n";
        }
        else
        {
            std::cout << name << ",p50=" << percentile(*samples, 0.5)
                      << ",p95=" << percentile(*samples, 0.95) << '\n';
        }
    }
}
} // namespace

/// @brief No production telemetry is collected; execution and capture are explicit benchmark
/// choices.
int main(int argc, char** argv)
{
    if (argc < 2 || argc > 3 || std::string_view{argv[1]}.starts_with("--") ||
        (argc == 3 && std::string_view{argv[2]} != "--warp"))
    {
        std::cerr << "usage: atlas_renderer_readiness_benchmark <asset-directory> [--warp]\n";
        return 1;
    }

    if (!atlas::renderer::backend_available())
    {
        std::cerr << "native graphics unavailable\n";
        return 1;
    }

    const bool warp = argc == 3 && std::string_view{argv[2]} == "--warp";
    const std::filesystem::path assets = argv[1];
    auto memory = std::make_shared<atlas::benchmarks::probe_resource>();
    auto capture = std::make_shared<atlas::diagnostics::profiler>();
    atlas::jobs::job_system_options job_options;
    job_options.worker_count = 4;
    job_options.scratch.upstream = memory.get();
    atlas::jobs::job_system jobs{job_options};
    if (!jobs.initialization().has_value())
    {
        std::cerr << "worker initialization failed\n";
        return 1;
    }

    atlas::window::window target{{"Readiness benchmark", 240, 180, false}};
    if (!target.valid())
    {
        std::fprintf(stderr, "Cannot open readiness window (%u)\n", target.error().native_code);
        return 1;
    }

    const auto lease = target.share_presentation();
    measurements results;
    atlas::render_host::render_loop loop{atlas::render_host::guarded_factory<
        atlas::render_host::frame_channel<atlas::render_host::empty_packet>>(
        [&]
        {
            auto handler = std::make_unique<measured_handler>(
                jobs, assets, memory, atlas::diagnostics::services{{}, capture}, results);
            if (!handler->initialize(lease, warp, memory))
            {
                handler.reset();
            }

            return handler;
        })};
    bool failed = false;
    const auto pump = [&]() noexcept
    {
        if (!target.poll_events().error.ok() || !target.wait_for_events(1).ok())
        {
            failed = true;
        }
    };
    for (std::uint64_t frame = 1; frame <= 80 && !loop.finished() && !failed;)
    {
        if (loop.try_submit({frame, target.poll_events()}))
        {
            ++frame;
        }

        pump();
    }

    if (!loop.try_stop_and_join(pump).has_value())
    {
        std::fputs("Readiness render lifecycle failed\n", stderr);
        return 1;
    }

    if (failed)
    {
        std::fprintf(stderr, "Readiness window message processing failed\n");
        return 1;
    }

    report(results);
    std::cout << "pmr_peak_requested_bytes=" << memory->peak.load()
              << "; encoded_peak_bytes=" << results.streaming.peak_resident_bytes
              << "; peak_io=" << results.streaming.peak_io_in_flight
              << "; peak_queued_frames=" << loop.statistics().peak_queued << '\n';
    return results.cpu.size() == 64 && capture->statistics().errors == 0 ? 0 : 1;
}
