/** @file @brief Per-policy frame measurement, reference comparison and allocation census. */
#pragma once
#include "../jobs/allocation_counter.hpp"
#include "../ui/layout_probe.hpp"
#include "fixture_validation.hpp"
#include "readiness_scenarios.hpp"
#include <algorithm>
#include <atlas/ui/paint_engine.hpp>
#include <chrono>
#include <iostream>

namespace atlas::ui_content::readiness
{
using clock_type = std::chrono::steady_clock;                ///< Monotonic owner-thread wall time.
inline constexpr ui::layout_rect viewport{0, 0, 1920, 1080}; ///< Common logical resolution.

/// @brief Separate compositor work from host startup and optional trace capture.
struct sample
{
    double us = 0;       ///< Owner frame wall time through paint completion.
    double dispatch = 0; ///< Owner model/input mutation interval.
    double layout = 0;   ///< Capture, layout calculation and geometry publication interval.
    double paint = 0;    ///< Paint capture, preparation, tessellation, join and packet replacement.
    std::size_t arranged = 0;    ///< Nodes recalculated in the most recent layout.
    std::size_t layout_jobs = 0; ///< Joined layout admissions.
    std::size_t paint_jobs = 0;  ///< Joined paint admissions.
};

using frame_result =
    result<sample, std::string_view>; ///< Preserve a failed frame without a sample.

/// @brief Use the same execution configuration for timing, reporting and the allocation census.
struct policy_config
{
    std::string_view name; ///< Stable report label.
    bool parallel;         ///< Admit parallel layout and paint work.
    jobs::range_execution assignment = jobs::range_execution::chunks; ///< Worker assignment mode.
};

/// @brief The sequential reference always precedes both candidate policies.
inline constexpr std::array configurations{
    policy_config{"serial", false}, policy_config{"candidate", true},
    policy_config{"single_task", true, jobs::range_execution::single_task}};

/// @brief Run policies on independent compositions with the same authored values.
class policy
{
  public:
    /// @brief Initialize caches and publish input geometry outside the timed interval.
    policy(const document& source, const construction& options, const jobs::job_dispatcher& workers,
           update change, policy_config config)
        : view_{instance::build(source, options)},
          layout_{workers,
                  ui::layout_limits{4096, 256, config.parallel ? 8U : 1U,
                                    config.parallel ? 128U : 0U, config.assignment},
                  options.memory, options.diagnostics},
          paint_{workers,
                 ui::paint_limits{4096, 128, 8,
                                  config.parallel ? ui::paint_execution::chunks
                                                  : ui::paint_execution::sequential,
                                  config.assignment},
                 options.memory, options.diagnostics},
          change_{change}
    {
        if (view_)
        {
            geometry_ = layout_.update(view_->tree(), viewport);
            if (!geometry_.status() || !start(*view_, change))
            {
                view_.reset();
            }
        }
    }

    /// @brief Time frame dispatch, ordered writes, layout publication and paint packet replacement.
    frame_result frame(std::size_t index)
    {
        const auto begin = clock_type::now();
        if (!view_ || !dispatch(*view_, geometry_, index + 2))
        {
            return frame_result::failure(std::string_view{"Frame setup or dispatch failed"});
        }

        const auto dispatched = clock_type::now();
        auto bounds = viewport;
        if (change_ == update::resize && index % 2 == 0)
        {
            bounds.width -= 160;
        }

        auto& tree = view_->tree();
        const auto previous_revision = geometry_.revision();
        geometry_ = layout_.update(tree, bounds);
        if (!geometry_.status())
        {
            return frame_result::failure(std::string_view{"Layout refused"});
        }

        if ((change_ == update::material || change_ == update::drawer) &&
            geometry_.revision() != previous_revision)
        {
            return frame_result::failure(
                std::string_view{"A paint-only animation invalidated layout"});
        }

        const auto laid_out = clock_type::now();
        packet_ = paint_.calculate(tree.snapshot(), geometry_);
        if (!packet_.status())
        {
            return frame_result::failure(std::string_view{"Paint refused"});
        }

        const auto end = clock_type::now();
        const auto layout = layout_.statistics();
        return frame_result::success(
            sample{std::chrono::duration<double, std::micro>(end - begin).count(),
                   std::chrono::duration<double, std::micro>(dispatched - begin).count(),
                   std::chrono::duration<double, std::micro>(laid_out - dispatched).count(),
                   std::chrono::duration<double, std::micro>(end - laid_out).count(),
                   layout.arranged_nodes, layout.admitted_jobs, paint_.statistics().admitted_jobs});
    }

    /// @brief Check numeric geometry and complete painter order across owner identities.
    benchmark_status check(const policy& reference, std::size_t expected_ticks) const
    {
        const auto geometry_value = [](ui::layout_item item)
        {
            item.target.session = 0;
            return item;
        };
        const auto quad_value = [](ui::paint_quad quad)
        {
            quad.target.session = 0;
            return quad;
        };
        const auto* context = view_->try_model("frame");
        if (!context)
        {
            return benchmark_status::failure(std::string{"Missing frame model"});
        }

        const auto& model = *context;
        if (model.integer(model.description().field("ticks")) !=
            static_cast<std::int64_t>(expected_ticks))
        {
            return benchmark_status::failure(std::string{"Frame model tick mismatch"});
        }

        if (packet_.quads().empty())
        {
            return benchmark_status::failure(std::string{"Frame produced no paint quads"});
        }

        if (!std::ranges::equal(geometry_.items(), reference.geometry_.items(),
                                std::ranges::equal_to{}, geometry_value, geometry_value))
        {
            return benchmark_status::failure(
                std::string{"Geometry differs from the sequential reference"});
        }

        if (!std::ranges::equal(packet_.quads(), reference.packet_.quads(), std::ranges::equal_to{},
                                quad_value, quad_value))
        {
            return benchmark_status::failure(
                std::string{"Paint differs from the sequential reference"});
        }

        return benchmark_status::success();
    }

  private:
    std::unique_ptr<instance> view_; ///< Owner-affine composition and ordered command source.
    ui::layout_engine layout_;       ///< Policy-specific persistent geometry cache.
    ui::paint_engine paint_;         ///< Policy-specific paint scheduler.
    ui::layout_snapshot geometry_;   ///< Input geometry for the next frame.
    ui::paint_snapshot packet_;      ///< Retain one consumer packet between frames.
    update change_;                  ///< Scenario mutation applied on the owner.
};

/// @brief Close the process-wide allocation window even when a measured frame fails.
class allocation_window
{
  public:
    /// @brief Start counting after warmup.
    explicit allocation_window(jobs::workloads::allocation_counts& counts) : counts_{counts}
    {
        jobs::workloads::begin_allocation_counting();
    }

    allocation_window(const allocation_window&) = delete; ///< One window owns the process counter.
    allocation_window& operator=(const allocation_window&) = delete; ///< Ownership stays scoped.

    /// @brief Retire the counter before formatting output.
    ~allocation_window()
    {
        counts_ = jobs::workloads::end_allocation_counting();
    }

  private:
    jobs::workloads::allocation_counts& counts_; ///< Destination owned by the enclosing census.
};

/// @brief Run an untimed, scoped PMR census and demand complete resource retirement.
inline benchmark_status census(const document& source, construction options,
                               const jobs::job_dispatcher& workers, update change,
                               policy_config config)
{
    const auto memory = std::make_shared<ui::benchmarks::probe_resource>();
    options.memory = memory;
    {
        policy measured{source, options, workers, change, config};
        const auto warm = measured.frame(0);
        if (const auto* error = warm.error_if())
        {
            return benchmark_status::failure(std::string{*error});
        }

        const auto retained = memory->live.load();
        memory->reset();
        jobs::workloads::allocation_counts allocations{};
        const auto observation = [&]
        {
            const allocation_window window{allocations};
            return measured.frame(1);
        }();
        if (const auto* error = observation.error_if())
        {
            return benchmark_status::failure(std::string{*error});
        }

        std::cout << config.name << " pmr_retained_before=" << retained
                  << " pmr_peak=" << memory->peak.load() << " pmr_calls=" << memory->calls.load()
                  << " pmr_retained_after=" << memory->live.load()
                  << " cpp_requests=" << allocations.calls
                  << " cpp_bytes=" << allocations.requested_bytes << '\n';
    }

    if (memory->live.load() != 0)
    {
        return benchmark_status::failure(
            std::string{"Readiness frame leaked host PMR allocations"});
    }

    // The Release reference excludes checked STL iterator storage.
    constexpr std::size_t peak_budget = 5U * 1024U * 1024U;
    if (std::string_view{ATLAS_READINESS_BUILD} == "Release" && memory->peak.load() > peak_budget)
    {
        return benchmark_status::failure(std::format("{} PMR peak {} exceeds {} bytes", config.name,
                                                     memory->peak.load(), peak_budget));
    }

    return benchmark_status::success();
}
} // namespace atlas::ui_content::readiness
