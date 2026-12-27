/** @file @brief Layout benchmark state and requested PMR accounting, separate from process RSS. */
#pragma once
#include "../consumer_support/probe_resource.hpp"
#include <atlas/ui/element_tree.hpp>
#include <atlas/ui/layout_engine.hpp>

namespace atlas::ui::benchmarks
{
using atlas::benchmarks::probe_resource;

/// @brief Fixed reproducible scenario shape, separate from scheduling policy.
struct layout_case
{
    const char* name;        ///< Stable scenario identity.
    std::uint32_t panels;    ///< Independent sibling panels per root.
    std::uint32_t leaves;    ///< Lightweight children per panel.
    std::uint32_t depth = 0; ///< Unary wrappers before panel fan-out.
    std::uint32_t roots = 1; ///< Independently cached roots.
    bool related = false;    ///< Directional canvas dependencies affect arrangement only.
    bool unchanged = false;  ///< Exercise cached calculation while still capturing input.
};

/// @brief Policy states share the application's worker pool and identical logical inputs.
struct layout_probe
{
    layout_probe(jobs::job_dispatcher dispatcher, layout_case scenario, layout_limits policy,
                 diagnostics::services destinations); ///< Build outside timed intervals.
    std::shared_ptr<probe_resource> memory = std::make_shared<probe_resource>(); ///< PMR lifetime.
    element_tree tree;                   ///< Separate session for each policy.
    layout_engine engine;                ///< Persistent exact cache.
    element_handle changed;              ///< Same logical leaf is changed per frame.
    std::vector<element_handle> changes; ///< One leaf per root for a fully dirty forest.
    bool ready = false;                  ///< All scenario writes succeeded.
    bool unchanged = false;              ///< Cached-case mutation policy.
    layout_snapshot last;                ///< Keep exactly one consumer result per policy.
    std::size_t roots = 1;               ///< Used to report the per-phase live-task upper bound.
    std::uint32_t max_chunks = 1; ///< Scheduling cap, distinct from actual total admitted jobs.
};

int run_layout_benchmark(bool smoke, bool profile); ///< XML output; no timing threshold assertions.
int run_scroll_benchmark(bool smoke);  ///< Offset-only update, paint and sparse PMR census.
int run_virtual_benchmark(bool smoke); ///< Realization, layout, paint, input and memory census.
int run_accessibility_benchmark(bool smoke); ///< Full semantic capture/publication census.
int run_focus_benchmark(bool smoke); ///< Compare identical automatic/explicit focus requests.
int run_paint_benchmark(bool smoke); ///< Measure independent paint policies after checked setup.
int run_grid_benchmark(
    bool smoke); ///< Dirty-grid capture/layout/paint reference and memory census.
} // namespace atlas::ui::benchmarks
