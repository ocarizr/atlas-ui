/** @file @brief Offset-only layout/paint cost and PMR requested bytes without timing gates. */
#include "layout_probe.hpp"
#include <algorithm>
#include <atlas/jobs/job_system.hpp>
#include <atlas/ui/paint_engine.hpp>
#include <chrono>
#include <iostream>
#include <vector>

namespace atlas::ui::benchmarks
{
namespace
{
/// @brief One deterministic list with all content retained; this is not virtualization.
class scroll_probe
{
  public:
    explicit scroll_probe(const jobs::job_dispatcher& dispatcher, unsigned count)
        : tree({count + 2}), layout(dispatcher, {}, memory), paint(dispatcher, {}, memory)
    {
        viewport = tree.create();
        if (!tree.set_panel(viewport, scroll_layout{}))
        {
            return;
        }

        const auto stack = tree.create(viewport);
        if (!tree.set_panel(stack, vertical_layout{2}))
        {
            return;
        }

        for (unsigned index = 0; index < count; ++index)
        {
            const auto child = tree.create(stack);
            if (!tree.set_panel(child, leaf_layout{}))
            {
                return;
            }

            layout_style style;
            style.intrinsic = {100, 18};
            if (!tree.set_layout(child, style))
            {
                return;
            }

            paint_style visual;
            visual.fill = true;
            if (!tree.set_paint(child, visual))
            {
                return;
            }
        }

        if (!tree.set_viewport({0, 0, 800, 600}))
        {
            return;
        }

        result = layout.calculate(tree.snapshot());
    } ///< Startup is outside measured update intervals.

    bool sample(unsigned iteration, double& total)
    {
        if (!result.status())
        {
            return false;
        }

        const auto start = std::chrono::steady_clock::now();
        if (!tree.set_panel(viewport,
                            scroll_layout{false, true, {0, static_cast<float>(iteration % 200)}}))
        {
            return false;
        }

        const auto source = tree.snapshot();
        result = layout.calculate(source);
        const auto output = paint.calculate(source, result);
        const auto end = std::chrono::steady_clock::now();
        if (!result.status() || !output.status() || layout.statistics().measured_nodes != 0 ||
            layout.statistics().arranged_nodes != 0 || result.scrolls().size() != 1 ||
            output.quads().empty())
        {
            std::cerr << "scroll benchmark invalidated numeric layout or lost paint" << "\n";
            return false;
        }

        total += std::chrono::duration<double, std::micro>{end - start}.count();
        return true;
    } ///< Include mutation, capture, cached calculation and paint preparation in wall time.

    std::shared_ptr<probe_resource> memory = std::make_shared<probe_resource>(); ///< Shared PMR.
    element_tree tree;       ///< Owns the complete unvirtualized list.
    layout_engine layout;    ///< Numeric cache uses the application's shared pool.
    paint_engine paint;      ///< Default sequential painter, without artificial job admission.
    element_handle viewport; ///< Single scroll owner.
    layout_snapshot result;  ///< Keep one consumer packet across frames.
};
} // namespace

/// @brief Report local observations, never a hardware-dependent CI pass/fail threshold.
int run_scroll_benchmark(bool smoke)
{
    jobs::job_system pool{2};
    if (!pool.initialization().has_value())
    {
        return 1;
    }

    std::cout << "<scroll_benchmark profiling_compiled=\"" << diagnostics::instrumentation_enabled
              << "\">\n";
    for (const unsigned count : {32U, 1024U, 8192U})
    {
        scroll_probe probe{pool.dispatcher(), count};
        double warmup = 0;
        for (unsigned iteration = 0; iteration < 3; ++iteration)
        {
            if (!probe.sample(iteration, warmup))
            {
                return 1;
            }
        }

        std::vector<double> samples;
        samples.reserve(smoke ? 3U : 30U);
        for (unsigned iteration = 0; iteration < (smoke ? 3U : 30U); ++iteration)
        {
            double elapsed = 0;
            if (!probe.sample(iteration + 3, elapsed))
            {
                return 1;
            }

            samples.push_back(elapsed);
        }

        std::sort(samples.begin(), samples.end());
        probe.memory->reset();
        const auto retained = probe.memory->live.load();
        if (!probe.sample(100, warmup))
        {
            return 1;
        }

        std::cout << "  <case nodes=\"" << count + 2 << "\" update_p50_us=\""
                  << samples[(samples.size() - 1) / 2] << "\" update_p95_us=\""
                  << samples[(samples.size() - 1) * 95 / 100] << "\" pmr_calls=\""
                  << probe.memory->calls.load() << "\" retained_pmr_bytes=\"" << retained
                  << "\" peak_pmr_bytes=\"" << probe.memory->peak.load()
                  << "\" scroll_item_bytes=\"" << sizeof(scroll_item) << "\"/>\n";
    }

    std::cout << "</scroll_benchmark>\n";
    return 0;
}
} // namespace atlas::ui::benchmarks
