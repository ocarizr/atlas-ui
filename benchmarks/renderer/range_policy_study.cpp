/** @file @brief Native recording policies, exact readback and separate allocation censuses. */
#include "range_policy_study.hpp"
#include "../consumer_support/stream_load.hpp"
#include "../jobs/allocation_counter.hpp"
#include "recording_workload.hpp"
#include <algorithm>
#include <atlas/renderer_jobs/executor.hpp>
#include <chrono>
#include <cmath>
#include <iostream>

namespace atlas::renderer_jobs::benchmarks
{
namespace
{
using clock_type = std::chrono::steady_clock; ///< Monotonic coordinator CPU wall interval.

/// @brief Match command-list plans for both worker assignments; serial uses one native list.
renderer::completion_token submit(workload& work, const renderer::frame_plan& plan,
                                  executor& single, executor& chunks, std::size_t policy)
{
    if (policy == 0)
    {
        return work.renderer.submit(plan);
    }

    return work.renderer.submit(plan, policy == 1 ? single : chunks, {1, 4, true});
}

/// @brief Nearest-rank percentile, preserving every retained observation.
double quantile(std::vector<double> values, double fraction)
{
    std::ranges::sort(values);
    return values.at(static_cast<std::size_t>(std::ceil(fraction * double(values.size()))) - 1);
}

/// @brief GPU waits and exact readback are outside the CPU submission interval.
void measure(workload& work, workload_size size, jobs::job_system& pool, bool smoke, bool loaded)
{
    const auto plan = work.frame(size);
    executor single{pool.dispatcher(), {1, jobs::range_execution::single_task}};
    executor chunks{pool.dispatcher()};
    work.resources.wait(work.renderer.submit(plan));
    const auto reference = work.resources.readback(work.target);
    const std::array names{"serial", "single_task", "chunks"};
    std::array<std::vector<double>, 3> times;
    std::array<std::uint32_t, 3> lists{};
    const auto traffic = loaded ? std::make_unique<atlas::benchmarks::stream_load>(pool) : nullptr;
    for (std::size_t frame = 0; frame < (smoke ? 5U : 103U); ++frame)
    {
        for (std::size_t offset = 0; offset < names.size(); ++offset)
        {
            const auto policy = (frame + offset) % names.size();
            work.renderer.collect();
            work.resources.collect();
            const auto start = clock_type::now();
            const auto done = submit(work, plan, single, chunks, policy);
            const auto end = clock_type::now();
            work.resources.wait(done);
            if (work.resources.readback(work.target) != reference)
            {
                throw std::runtime_error{"recording policy readback differs"};
            }

            lists[policy] = work.renderer.last_recording().command_lists;
            if (frame >= 3)
            {
                times[policy].push_back(
                    std::chrono::duration<double, std::micro>{end - start}.count());
            }
        }
    }

    if (lists[1] != lists[2])
    {
        throw std::runtime_error{"worker recording plans differ"};
    }

    if (traffic)
    {
        const auto stats = traffic->finish();
        std::cout << "stream_load reads=" << traffic->completed()
                  << " bytes_per_read=262144 peak_resident=" << stats.peak_resident_bytes
                  << " resident_after=" << stats.resident_bytes << '\n';
        std::cout << "urgent samples=" << traffic->completed()
                  << " p50_us=" << traffic->urgent_us(.5) << " p95_us=" << traffic->urgent_us(.95)
                  << " p99_us=" << traffic->urgent_us(.99) << '\n';
    }

    std::cout << "case draws=" << size.draws << " passes=" << size.passes
              << " workers=" << pool.statistics().workers << '\n';
    for (std::size_t policy = 0; policy < names.size(); ++policy)
    {
        pool.wait_idle();
        jobs::workloads::begin_allocation_counting();
        jobs::workloads::allocation_counts allocations;
        try
        {
            work.resources.wait(submit(work, plan, single, chunks, policy));
            pool.wait_idle();
            allocations = jobs::workloads::end_allocation_counting();
        }
        catch (...)
        {
            (void)jobs::workloads::end_allocation_counting();
            throw;
        }

        std::cout << "policy name=" << names[policy] << " p50_us=" << quantile(times[policy], .5)
                  << " p95_us=" << quantile(times[policy], .95)
                  << " p99_us=" << quantile(times[policy], .99)
                  << " command_lists=" << lists[policy] << " cpp_requests=" << allocations.calls
                  << " cpp_bytes=" << allocations.requested_bytes << '\n';
        for (std::size_t index = 0; index < times[policy].size(); ++index)
        {
            std::cout << "sample policy=" << names[policy] << " index=" << index
                      << " us=" << times[policy][index] << '\n';
        }
    }
}
} // namespace

/// @brief Explicitly selected backend and warmed one/four-worker pools with equal draw plans.
int run_range_policy_study(bool warp, bool smoke, bool loaded)
{
    jobs::workloads::verify_allocation_counter();
    renderer::device_options options;
    options.debug = renderer::debug_validation::disabled;
    if (warp)
    {
        options.adapter = renderer::adapter_preference::software;
    }

    renderer::device graphics{options};
    workload work{graphics};
    std::cout << "renderer_range_policy schema=1 samples=" << (smoke ? 2 : 100)
              << " stream_load=" << loaded << " adapter=" << graphics.info().adapter_name
              << " compiler=" << ATLAS_BENCHMARK_COMPILER << '\n';
    for (const auto workers : {1U, 4U})
    {
        jobs::job_system pool{workers};
        for (const auto size : (smoke ? std::vector<workload_size>{{64, 2}}
                                      : std::vector<workload_size>{{64, 1}, {4096, 1}, {16384, 8}}))
        {
            measure(work, size, pool, smoke, loaded);
        }
    }

    graphics.wait_idle();
    return 0;
}
} // namespace atlas::renderer_jobs::benchmarks
