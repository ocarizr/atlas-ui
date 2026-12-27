/** @file @brief Compare sampled and shared-time material animation through Direct3D 12. */
#include "material_workload.hpp"
#include <algorithm>
#include <atlas/jobs/job_system.hpp>
#include <atlas/ui_renderer/paint_renderer.hpp>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>

namespace atlas::ui_renderer::benchmarks
{
namespace
{
using clock_type = std::chrono::steady_clock;          ///< Coordinator wall time.
constexpr renderer::surface_extent extent{1920, 1080}; ///< Offscreen render size.
constexpr unsigned warmups = 6;                        ///< Warm the render path before sampling.

/// @brief Keep hardware selection and native validation explicit in the report.
renderer::device_options device_options(bool warp)
{
    renderer::device_options options;
    options.adapter = warp ? renderer::adapter_preference::software
                           : renderer::adapter_preference::prefer_hardware;
    options.debug = renderer::debug_validation::disabled;
    return options;
}

/// @brief Compare RGBA8 output, allowing one code value for periodic floating-point evaluation.
bool pixels_match(std::span<const std::byte> expected, std::span<const std::byte> actual)
{
    return std::ranges::equal(expected, actual,
                              [](std::byte a, std::byte b)
                              {
                                  return std::abs(std::to_integer<int>(a) -
                                                  std::to_integer<int>(b)) <= 1;
                              });
}

/// @brief Report tails without setting timing thresholds in CI.
void report(std::string_view name, std::vector<double> samples)
{
    if (samples.empty())
    {
        std::cout << ' ' << name << "=unavailable";
        return;
    }

    std::ranges::sort(samples);
    const auto percentile = [&](double fraction)
    {
        return samples.at(
            static_cast<std::size_t>(std::ceil(fraction * static_cast<double>(samples.size()))) -
            1);
    };
    std::cout << ' ' << name << "_p50=" << percentile(0.50) << ' ' << name
              << "_p95=" << percentile(0.95) << ' ' << name << "_p99=" << percentile(0.99);
}

/// @brief Own one shader, render target and persistent worker pool for all observations.
struct probe
{
    renderer::resource_store& resources; ///< Retain resources until completion.
    renderer::pass_renderer& passes;     ///< Timestamp the native graphics pass.
    paint_renderer& adapter;             ///< Regular production UI submission path.
    renderer::texture_handle target;     ///< Reused offscreen color attachment.
    jobs::job_system workers{4};         ///< CPU layout/paint uses the application pool.
};

/// @brief Print the failed invariant and stop the current probe.
bool rejected(std::string_view message)
{
    std::cerr << message << '\n';
    return false;
}

/// @brief Read back only after a complete, fence-approved submission.
std::optional<std::vector<std::byte>>
capture_frame(probe& host, const paint_result<renderer::completion_token>& submitted)
{
    if (!submitted.has_value() || !host.resources.try_wait(*submitted.value_if()).has_value())
    {
        return std::nullopt;
    }

    auto readback = host.resources.try_readback(host.target);
    if (!readback.has_value())
    {
        return std::nullopt;
    }

    return std::move(*readback.value_if());
}

/// @brief Publish sampled values into the tree and require unchanged geometry and order.
std::optional<ui::paint_snapshot> sample_packet(ui::element_tree& tree, ui::paint_engine& paint,
                                                const ui::layout_snapshot& geometry,
                                                std::span<const ui::element_handle> cards,
                                                scenario shape, float phase)
{
    for (std::size_t index = 0; index < cards.size(); ++index)
    {
        tree.set_material(cards[index], card_material(shape, {.card = index, .time = phase}));
    }

    auto packet = paint.calculate(tree.snapshot(), geometry);
    if (packet.revision() != geometry.revision() || packet.quads().size() != cards.size())
    {
        return std::nullopt;
    }

    return packet;
}

/// @brief Verify GPU shared time matches sampled time, including wrap, seek and replay.
bool verify_pixels(probe& host, ui::element_tree& tree, ui::paint_engine& paint,
                   const ui::layout_snapshot& geometry, std::span<const ui::element_handle> cards,
                   scenario shape, const ui::paint_snapshot& cached)
{
    std::vector<std::byte> replay;
    for (const float phase : {0.9375F, 0.5F, 0.9375F})
    {
        const auto sampled = sample_packet(tree, paint, geometry, cards, shape, phase);
        if (!sampled)
        {
            return rejected("Material animation invalidated fixed geometry");
        }

        const auto expected =
            capture_frame(host, host.adapter.submit(*sampled, host.target, extent));
        auto actual = capture_frame(
            host, host.adapter.submit_quads({cached.viewport(), cached.quads(), phase}, host.target,
                                            extent));
        if (!expected || !actual || !pixels_match(*expected, *actual) ||
            (phase == 0.5F && replay == *actual) ||
            (phase == 0.9375F && !replay.empty() && replay != *actual))
        {
            return rejected("Material GPU playback or pixel comparison failed");
        }

        if (replay.empty())
        {
            replay = std::move(*actual);
        }
    }

    return true;
}

/// @brief Retain independent CPU and GPU intervals for one material update policy.
struct samples
{
    std::vector<double> prepare; ///< Owner sampling and paint packet creation.
    std::vector<double> submit;  ///< Adapter CPU preparation, upload submission and recording.
    std::vector<double> gpu;     ///< Fence-completed pass timestamps.
};

struct frame_input
{
    float shared_phase;         ///< Zero after owner sampling, explicit clock for shared time.
    double prepare_us;          ///< CPU time that produced or acquired the packet.
    std::size_t expected_draws; ///< Expected batches from the fixture's material pattern.
}; ///< Submission inputs and observations for one frame.

/// @brief Exercise immutable shared time or per-element sampling through the same pass adapter.
bool measure_frame(probe& host, const ui::paint_snapshot& packet, frame_input frame,
                   samples* result)
{
    const auto previous = host.passes.try_gpu_timing();
    if (!previous.has_value())
    {
        return rejected("Initial GPU timing unavailable");
    }

    const auto before = previous.value_if()->completed_frames;
    const auto start = clock_type::now();
    const auto done = host.adapter.submit_quads(
        {packet.viewport(), packet.quads(), frame.shared_phase}, host.target, extent);
    const double submit_us =
        std::chrono::duration<double, std::micro>(clock_type::now() - start).count();
    if (!done.has_value() || !host.resources.try_wait(*done.value_if()).has_value() ||
        !host.passes.try_collect().has_value() || !host.resources.try_collect().has_value())
    {
        return rejected("Material submission failed");
    }

    const auto observed = host.passes.try_gpu_timing();
    if (!observed.has_value())
    {
        return rejected("Completed GPU timing unavailable");
    }

    const auto& timing = *observed.value_if();
    const auto draws = host.adapter.last_draws();
    const auto bytes = host.adapter.last_vertex_bytes();
    if (!draws.has_value() || !bytes.has_value() || *draws.value_if() != frame.expected_draws ||
        *bytes.value_if() != packet.quads().size() * 6 * sizeof(renderer::vertex))
    {
        return rejected("Material draw batching or vertex upload changed");
    }

    if (result != nullptr)
    {
        result->prepare.push_back(frame.prepare_us);
        result->submit.push_back(submit_us);
        if (timing.completed_frames > before)
        {
            result->gpu.push_back(timing.last_duration_us);
        }
    }

    return true;
}

struct workload_size
{
    unsigned cards;  ///< Number of painted nodes.
    unsigned frames; ///< Recorded frames for each policy.
}; ///< Select the smoke or full benchmark workload.

/// @brief Match layouts and use known rectangle coverage to compare rasterization pressure.
bool run(probe& host, scenario shape, workload_size size)
{
    ui::element_tree tree;
    const auto cards = populate(tree, shape, size.cards);
    ui::layout_engine layout{host.workers.dispatcher()};
    const auto geometry = layout.update(
        tree, {0, 0, static_cast<float>(extent.width), static_cast<float>(extent.height)});
    ui::paint_engine paint{host.workers.dispatcher()};
    const auto cached = paint.calculate(tree.snapshot(), geometry);
    const auto expected_draws = shape.staggered ? cards.size() : 1U;
    if (cached.quads().size() != cards.size())
    {
        return rejected("Material workload no longer has known coverage");
    }

    for (std::size_t index = 0; index < cached.quads().size(); ++index)
    {
        const auto& quad = cached.quads()[index];
        if (quad.target != cards[index] || quad.bounds != card_bounds(shape, index) ||
            ui::try_intersect_clip(quad.bounds, quad.clip) != quad.bounds)
        {
            return rejected("Material workload changed order or rectangle coverage");
        }
    }

    if (!verify_pixels(host, tree, paint, geometry, cards, shape, cached))
    {
        return false;
    }

    std::array<samples, 2> measured;
    for (unsigned frame = 0; frame < warmups + size.frames; ++frame)
    {
        const auto phase = static_cast<float>(frame % 64) / 64.0F;
        for (unsigned step = 0; step < measured.size(); ++step)
        {
            const auto index = (step + frame) % measured.size();
            const auto start = clock_type::now();
            const auto packet =
                index == 0 ? sample_packet(tree, paint, geometry, cards, shape, phase) : cached;
            const double prepare_us =
                std::chrono::duration<double, std::micro>(clock_type::now() - start).count();
            auto* retained = frame >= warmups ? &measured.at(index) : nullptr;
            if (!packet ||
                !measure_frame(host, *packet,
                               {index == 0 ? 0.0F : phase, prepare_us, expected_draws}, retained))
            {
                return rejected("Material animation or frame measurement failed");
            }
        }
    }

    const auto vertex_bytes = host.adapter.last_vertex_bytes();
    if (!vertex_bytes.has_value())
    {
        return rejected("Material upload statistics unavailable");
    }

    constexpr auto card_area = card_width * card_height;
    std::cout << shape.name << " cards=" << size.cards << " draws=" << expected_draws
              << " vertex_bytes=" << *vertex_bytes.value_if()
              << " submitted_pixels=" << size.cards * card_area
              << " unique_rectangle_pixels=" << size.cards / shape.layers * card_area
              << " rectangle_overdraw=" << shape.layers << '\n';
    for (auto& result : measured)
    {
        if (result.gpu.size() != (diagnostics::instrumentation_enabled ? size.frames : 0U))
        {
            return rejected("Material GPU samples did not complete");
        }

        std::cout << (&result == &measured.front() ? "sampled" : "shared");
        report("cpu_prepare_us", std::move(result.prepare));
        report("cpu_submit_us", std::move(result.submit));
        report("gpu_pass_us", std::move(result.gpu));
        std::cout << '\n';
    }

    return true;
}
} // namespace
} // namespace atlas::ui_renderer::benchmarks

/// @brief Run on hardware by default and on WARP for reproducible smoke coverage.
int main(int argc, char** argv)
{
    using namespace atlas::ui_renderer::benchmarks;

    const std::string_view mode = argc == 2 ? argv[1] : "";
    if (argc > 2 || (argc == 2 && mode != "--warp" && mode != "--smoke"))
    {
        std::cerr << "use --warp, --smoke or no arguments\n";
        return 1;
    }

    const bool smoke = mode == "--smoke";
    const auto capture = std::make_shared<atlas::diagnostics::profiler>();
    const atlas::diagnostics::services sinks{{}, capture};
    auto device = atlas::renderer::device::try_create(device_options(!mode.empty()), {}, sinks);
    if (!device.has_value())
    {
        std::cerr << "Could not create the graphics device\n";
        return 1;
    }

    auto& graphics = **device.value_if();
    const auto details = graphics.try_info();
    auto storage = atlas::renderer::resource_store::try_create(graphics);
    if (!details.has_value() || !storage.has_value())
    {
        std::cerr << "Could not access device resources\n";
        return 1;
    }

    const auto& info = *details.value_if();
    auto& resources = **storage.value_if();
    atlas::renderer::pass_renderer passes{resources};
    auto adapter = atlas::ui_renderer::paint_renderer::create(resources, passes, {}, sinks);
    const auto target = resources.try_create_texture(
        {extent.width, extent.height, atlas::renderer::texture_role::color_target});
    if (!adapter.has_value() || !target.has_value())
    {
        std::cerr << "Material renderer admission failed\n";
        return 1;
    }

    probe host{resources, passes, **adapter.value_if(), *target.value_if()};
    std::cout << "adapter=" << info.adapter_name << " software=" << info.software
              << " compiler=" << ATLAS_MATERIAL_COMPILER << " config=" << ATLAS_MATERIAL_BUILD
              << " profiling=" << atlas::diagnostics::instrumentation_enabled
              << " viewport=" << extent.width << 'x' << extent.height
              << " samples=" << (smoke ? 2 : 64) << " warmups=" << warmups << '\n';
    for (const auto shape :
         {scenario{"uniform_grid", 1, false}, scenario{"staggered_grid", 1, true},
          scenario{"uniform_overlap", 4, false}})
    {
        if (!run(host, shape, {.cards = smoke ? 8U : 192U, .frames = smoke ? 2U : 64U}))
        {
            return 1;
        }
    }

    if (!run(host, {"overlap_baseline", 1, false},
             {.cards = smoke ? 2U : 48U, .frames = smoke ? 2U : 64U}))
    {
        return 1;
    }

    return capture->statistics().errors == 0 ? 0 : 1;
}
