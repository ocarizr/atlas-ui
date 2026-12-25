/** @file @brief Combined runtime graphs with explicit chains, fan-in and descendant joins. */
#include "overhead_study.hpp"
#include <array>
#include <atlas/jobs/job_system.hpp>
#include <atlas/jobs_diagnostics/causal_trace.hpp>

namespace atlas::jobs_diagnostics::benchmarks
{
/// @brief Repeated local IDs in two runtimes must remain distinct after native Chrome import.
bool causal_study(std::ostream& output)
{
    std::array<jobs::job_trace_report, 2> reports{};
    for (auto& report : reports)
    {
        jobs::job_system_options options;
        options.worker_count = 2;
        options.trace_capacity = 8;
        jobs::job_system pool{options};
        if (!pool.initialization().has_value())
        {
            return false;
        }

        const auto root = pool.dispatcher().try_run("root \"quoted\"",
                                                    [](jobs::job_context& context) noexcept
                                                    {
                                                        return context
                                                            .try_spawn("child",
                                                                       [](jobs::job_context&)
                                                                       {
                                                                       })
                                                            .admission();
                                                    });
        const auto other = pool.dispatcher().try_fence("other", {});
        const std::array inputs{root, other};
        const auto joined = pool.dispatcher().try_fence("fan-in", inputs);
        const auto tail = pool.dispatcher()
                              .try_after(joined, "tail \xc3\xa9",
                                         [](jobs::job_context&)
                                         {
                                         })
                              .wait_result();
        if (!pool.try_shutdown().has_value() || !tail.has_value())
        {
            return false;
        }

        report = pool.trace_report();
    }

    const std::array captures{causal_capture{reports.front(), 1},
                              causal_capture{reports.back(), 2}};
    return write_causal_trace(output, captures) == trace_status::success;
}
} // namespace atlas::jobs_diagnostics::benchmarks
