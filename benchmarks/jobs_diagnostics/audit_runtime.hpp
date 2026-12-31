/** @file @brief Per-case job admission and bounded terminal observer configuration. */
#pragma once
#include "audit_workload.hpp"
#include <atlas/diagnostics/services.hpp>
#include <atlas/jobs_diagnostics/observer.hpp>
#include <cstdio>

namespace atlas::jobs_diagnostics::benchmarks
{
/// @brief Exclude disk latency and output retention while preserving logger formatting.
class discard_sink final : public diagnostics::log_output
{
  public:
    bool append(std::string_view text) noexcept override
    {
        return !text.empty();
    } ///< Require a real formatted record.

    bool flush() noexcept override
    {
        return true;
    } ///< No outstanding output.
};

/// @brief Configure once per case, then reuse the same services across waves.
struct runtime
{
    runtime(scenario mode, std::size_t width)
        : nodes{width + 2}, records{nodes + 2 * width},
          log{mode.logging
                  ? std::make_shared<diagnostics::logger>(
                        diagnostics::logging_options{.level = diagnostics::log_level::debug,
                                                     .asynchronous = false,
                                                     .category_levels = {}},
                        std::make_shared<discard_sink>())
                  : nullptr},
          profile{mode.profiling
                      ? std::make_shared<diagnostics::profiler>(
                            diagnostics::profiling_options{true, 2 * nodes, 64 * nodes, 1})
                      : nullptr},
          pool{jobs::job_system_options{.worker_count = 4,
                                        .sanitizer = {},
                                        .scratch = {},
                                        .observer = make_observer(log, profile),
                                        .max_admission_records = records}}
    {
    } ///< Exactly one diamond fits the shared record budget.

    /// @brief Validate delivery counts only after all terminal observers have returned.
    bool verify(std::size_t waves) const
    {
        const auto stats = pool.statistics();
        if (stats.admission_records || stats.admission_peak != records ||
            stats.completed != nodes * waves || stats.failed || stats.skipped || stats.cancelled)
        {
            return false;
        }

        if (log)
        {
            const auto counts = log->statistics();
            if (counts.written != nodes * waves || counts.errors || counts.dropped)
            {
                return false;
            }
        }

        if (profile)
        {
            const auto counts = profile->statistics();
            if (counts.recorded != nodes * 2 || counts.errors || counts.dropped ||
                !counts.string_bytes || counts.string_bytes > nodes * 64)
            {
                return false;
            }
        }

        return true;
    }

    const std::size_t nodes;                        ///< Executable tasks including both endpoints.
    const std::size_t records;                      ///< One per node plus one per dependency.
    std::shared_ptr<diagnostics::logger> log;       ///< Optional synchronous backend.
    std::shared_ptr<diagnostics::profiler> profile; ///< Optional two events per node.
    jobs::job_system pool;                          ///< Destroy before the observer destinations.
};

/// @brief Use the same matrix for the observer-free timing process and allocation census.
template <class Run> int run_matrix(Run run)
{
    for (const auto width : {8U, 64U})
    {
        for (const auto mode : scenarios)
        {
            if (mode.profiling && !diagnostics::instrumentation_enabled)
            {
                continue;
            }

            if (!run(mode, width))
            {
                std::fprintf(stderr, "Job audit failed for %s, width %u\n", mode.name, width);
                return 1;
            }
        }
    }

    return 0;
}
} // namespace atlas::jobs_diagnostics::benchmarks
