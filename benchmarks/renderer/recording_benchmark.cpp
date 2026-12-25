/** @file @brief Reproducible CPU submission timing across sequential and coarse recording policies.
 */
#include "range_policy_study.hpp"
#include "recording_workload.hpp"
#include <algorithm>
#include <atlas/jobs/job_system.hpp>
#include <atlas/renderer/passes.hpp>
#include <atlas/renderer_jobs/executor.hpp>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <string_view>

namespace
{
using atlas::renderer_jobs::benchmarks::workload;
using atlas::renderer_jobs::benchmarks::workload_size;

/// @brief Report median CPU validation/record/join/submit time, excluding explicit GPU waits.
bool measure(workload& work, const atlas::renderer::frame_plan& frame,
             atlas::renderer_jobs::executor& executor, unsigned batches)
{
    std::vector<double> samples;
    for (unsigned iteration = 0; iteration < 9; ++iteration)
    {
        if (!work.renderer->try_collect().has_value() || !work.resources->try_collect().has_value())
        {
            return false;
        }

        const auto start = std::chrono::steady_clock::now();
        const auto done = batches == 1
                              ? work.renderer->try_submit(frame)
                              : work.renderer->try_submit(frame, executor, {1024, batches, true});
        const auto end = std::chrono::steady_clock::now();
        if (!done.has_value() || !work.resources->try_wait(*done.value_if()).has_value())
        {
            return false;
        }

        if (iteration >= 2)
        {
            samples.push_back(std::chrono::duration<double, std::micro>(end - start).count());
        }
    }

    std::sort(samples.begin(), samples.end());
    const auto recorded = work.renderer->try_last_recording();
    if (!recorded.has_value())
    {
        return false;
    }

    const auto& statistics = *recorded.value_if();
    std::cout << statistics.draws << ',' << frame.passes().size() << ',' << batches << ','
              << statistics.command_lists << ',' << samples[samples.size() / 2] << '\n';
    return true;
}
} // namespace

/// @brief Run manually on hardware or WARP; an unavailable backend is an explicit failure.
int main(int argc, char** argv)
{
    using namespace atlas;
    if (!renderer::backend_available())
    {
        std::cerr << "Native renderer unavailable\n";
        return 1;
    }

    if (argc >= 2 &&
        (std::string_view{argv[1]} == "--policy" || std::string_view{argv[1]} == "--policy-load" ||
         std::string_view{argv[1]} == "--policy-smoke"))
    {
        const std::string_view mode{argv[1]};
        if (argc > 3 || (argc == 3 && std::string_view{argv[2]} != "--warp"))
        {
            std::cerr << "policy study accepts only an optional --warp\n";
            return 1;
        }

        return renderer_jobs::benchmarks::run_range_policy_study(
            argc == 3 && std::string_view{argv[2]} == "--warp", mode == "--policy-smoke",
            mode == "--policy-load");
    }

    renderer::device_options options;
    options.debug = renderer::debug_validation::disabled;
    if (argc == 2 && std::string_view{argv[1]} == "--warp")
    {
        options.adapter = renderer::adapter_preference::software;
    }

    const auto selected = renderer::device::try_create(options);
    if (!selected.has_value())
    {
        std::cerr << "graphics device initialization failed\n";
        return 1;
    }

    auto& graphics = **selected.value_if();
    const auto info = graphics.try_info();
    jobs::job_system pool{4};
    if (!pool.initialization().has_value())
    {
        std::cerr << "worker initialization failed\n";
        return 1;
    }

    renderer_jobs::executor executor{pool.dispatcher()};
    workload work;
    if (!info.has_value() || !work.initialize(graphics))
    {
        std::cerr << "workload preparation failed\n";
        return 1;
    }

    std::cout << "adapter=" << info.value_if()->adapter_name
              << "; workers=4; median CPU microseconds; GPU waits excluded\n";
    std::cout << "draws,passes,max_batches,actual_lists,cpu_us\n";
    for (const auto passes : {std::size_t{1}, std::size_t{8}})
    {
        for (const auto draws :
             {std::size_t{64}, std::size_t{1024}, std::size_t{4096}, std::size_t{16384}})
        {
            const auto planned = work.frame({draws, passes});
            if (!planned.has_value())
            {
                return 1;
            }

            const auto& frame = *planned.value_if();
            for (const auto batches : {1U, 2U, 4U})
            {
                if (!measure(work, frame, executor, batches))
                {
                    std::cerr << "recording measurement failed\n";
                    return 1;
                }
            }
        }
    }

    return graphics.try_wait_idle().has_value() ? 0 : 1;
}
