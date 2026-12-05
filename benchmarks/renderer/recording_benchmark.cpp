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
void measure(workload& work, const atlas::renderer::frame_plan& frame,
             atlas::renderer_jobs::executor& executor, unsigned batches)
{
    std::vector<double> samples;
    for (unsigned iteration = 0; iteration < 9; ++iteration)
    {
        work.renderer.collect();
        work.resources.collect();
        const auto start = std::chrono::steady_clock::now();
        const auto done = batches == 1
                              ? work.renderer.submit(frame)
                              : work.renderer.submit(frame, executor, {1024, batches, true});
        const auto end = std::chrono::steady_clock::now();
        work.resources.wait(done);
        if (iteration >= 2)
        {
            samples.push_back(std::chrono::duration<double, std::micro>(end - start).count());
        }
    }

    std::sort(samples.begin(), samples.end());
    const auto statistics = work.renderer.last_recording();
    std::cout << statistics.draws << ',' << frame.passes().size() << ',' << batches << ','
              << statistics.command_lists << ',' << samples[samples.size() / 2] << '\n';
}
} // namespace

/// @brief Run manually on hardware or WARP; an unavailable backend is an explicit failure.
int main(int argc, char** argv)
{
    using namespace atlas;
    try
    {
        if (!renderer::backend_available())
        {
            std::cerr << "Native renderer unavailable\n";
            return 1;
        }

        if (argc >= 2 && (std::string_view{argv[1]} == "--policy" ||
                          std::string_view{argv[1]} == "--policy-load" ||
                          std::string_view{argv[1]} == "--policy-smoke"))
        {
            const std::string_view mode{argv[1]};
            if (argc > 3 || (argc == 3 && std::string_view{argv[2]} != "--warp"))
            {
                throw std::invalid_argument{"policy study accepts only an optional --warp"};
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

        renderer::device graphics{options};
        jobs::job_system pool{4};
        renderer_jobs::executor executor{pool.dispatcher()};
        workload work{graphics};
        std::cout << "adapter=" << graphics.info().adapter_name
                  << "; workers=4; median CPU microseconds; GPU waits excluded\n";
        std::cout << "draws,passes,max_batches,actual_lists,cpu_us\n";
        for (const auto passes : {std::size_t{1}, std::size_t{8}})
        {
            for (const auto draws :
                 {std::size_t{64}, std::size_t{1024}, std::size_t{4096}, std::size_t{16384}})
            {
                const auto frame = work.frame({draws, passes});
                for (const auto batches : {1U, 2U, 4U})
                {
                    measure(work, frame, executor, batches);
                }
            }
        }

        graphics.wait_idle();
        return 0;
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
