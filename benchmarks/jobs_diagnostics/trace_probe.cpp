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
        const auto root = pool.dispatcher().run("root \"quoted\"",
                                                [](jobs::job_context& context)
                                                {
                                                    context.spawn("child",
                                                                  [](jobs::job_context&)
                                                                  {
                                                                  });
                                                });
        const auto other = pool.dispatcher().fence("other", {});
        const std::array inputs{root, other};
        const auto joined = pool.dispatcher().fence("fan-in", inputs);
        pool.dispatcher()
            .after(joined, "tail \xc3\xa9",
                   [](jobs::job_context&)
                   {
                   })
            .wait();
        pool.shutdown();
        report = pool.trace_report();
    }

    const std::array captures{causal_capture{reports.front(), 1},
                              causal_capture{reports.back(), 2}};
    return write_causal_trace(output, captures) == trace_status::success;
}
} // namespace atlas::jobs_diagnostics::benchmarks
