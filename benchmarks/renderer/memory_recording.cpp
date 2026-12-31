/** @file @brief Compare two consecutive submissions with and without borrowed recording workers. */
#include "../consumer_support/probe_resource.hpp"
#include "../jobs_diagnostics/memory_counter.hpp"
#include "recording_workload.hpp"
#include <atlas/jobs/job_system.hpp>
#include <atlas/renderer_jobs/executor.hpp>
#include <chrono>
#include <iostream>

namespace atlas::renderer_jobs::benchmarks
{
/// @brief Exercise image ownership on the same offscreen device.
bool audit_content(renderer::device& graphics);

namespace
{
using namespace jobs_diagnostics::benchmarks;
using clock_type = std::chrono::steady_clock; ///< Instrumented coordinator latency.

/// @brief Keep generation IDs until after the renderer and job pool release their caches.
struct recording_probe
{
    std::array<std::size_t, 4> windows{}; ///< First pair and repeated pair per recording mode.

    bool measure(workload& work, jobs::job_system& pool)
    {
        const auto plan = work.frame({4096, 8});
        if (!plan.has_value())
        {
            return false;
        }

        executor workers{pool.dispatcher()};
        std::cout << "parallel,repeat,lists,batches,calls,requested,peak,submitted,collected,frees,"
                     "submit_us\n";
        for (std::size_t i = 0; i < windows.size(); ++i)
        {
            const bool parallel = i >= 2;
            const auto submit = [&]()
            {
                return parallel
                           ? work.renderer->try_submit(*plan.value_if(), workers, {1024, 4, true})
                           : work.renderer->try_submit(*plan.value_if());
            };
            const auto id = begin_memory_census();
            windows[i] = id;
            const auto start = clock_type::now();
            const auto first = submit();
            const auto second = submit();
            const auto elapsed =
                std::chrono::duration<double, std::micro>(clock_type::now() - start);
            const auto submitted = read_memory_census(id);
            const auto stats = work.renderer->try_last_recording();
            if (!id || !first.has_value() || !second.has_value() || !stats.has_value() ||
                stats.value_if()->draws != 4096 ||
                (stats.value_if()->worker_batches != 0) != parallel ||
                !pool.try_wait_idle().has_value() || pool.statistics().admission_records ||
                !work.resources->try_wait(*second.value_if()).has_value() ||
                !work.renderer->try_collect().has_value() ||
                !work.resources->try_collect().has_value())
            {
                std::cerr << "Recording or collection failed at pair " << i << '\n';
                return false;
            }

            pause_memory_census();
            const auto collected = read_memory_census(id);
#if defined(_WIN64) && defined(NDEBUG) && _ITERATOR_DEBUG_LEVEL == 0
            // Two ordered 4096-draw frames. See the five-run baseline in rendering_memory_audit.
            constexpr std::size_t budget = std::size_t{96} * 4096;
            if (!collected.peak || collected.peak > budget || collected.live)
            {
                std::cerr << "Recording peak " << collected.peak << ", retained " << collected.live
                          << '\n';
                return false;
            }
#endif
            std::cout << parallel << ',' << i % 2 << ',' << stats.value_if()->command_lists << ','
                      << stats.value_if()->worker_batches << ',' << collected.calls << ','
                      << collected.requested << ',' << collected.peak << ',' << submitted.live
                      << ',' << collected.live << ',' << collected.frees << ',' << elapsed.count()
                      << '\n';
        }

        return true;
    } ///< Wait only on the last token of each ordered pair.
};

/// @brief One pool and one set of immutable native inputs for both modes.
bool record(renderer::device& graphics, recording_probe& probe)
{
    jobs::job_system pool{4};
    workload work;
    if (!pool.initialization().has_value() || !work.initialize(graphics))
    {
        return false;
    }

    return probe.measure(work, pool) && pool.try_shutdown().has_value();
}
} // namespace

/// @brief Separate device PMR requests from the ordinary submission census.
bool audit_warp()
{
    const auto memory = std::make_shared<atlas::benchmarks::probe_resource>();
    recording_probe probe;
    {
        renderer::device_options options;
        options.debug = renderer::debug_validation::disabled;
        options.adapter = renderer::adapter_preference::software;
        const auto device = renderer::device::try_create(options, memory);
        if (!device.has_value() || !audit_content(**device.value_if()) ||
            !record(**device.value_if(), probe))
        {
            pause_memory_census();
            return false;
        }
    }
    std::cout << "device_pmr_calls,peak,closed\n"
              << memory->calls.load() << ',' << memory->peak.load() << ',' << memory->live.load()
              << '\n';
    for (const auto id : probe.windows)
    {
        const auto final = read_memory_census(id);
        if (final.live || final.calls != final.frees)
        {
            std::cerr << "Recording storage after shutdown: " << final.live << '\n';
            return false;
        }
    }

    return memory->live == 0;
}
} // namespace atlas::renderer_jobs::benchmarks
