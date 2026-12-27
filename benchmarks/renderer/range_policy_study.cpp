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
result<renderer::completion_token, renderer::recording_errc>
submit(workload& work, const renderer::frame_plan& plan, executor& single, executor& chunks,
       std::size_t policy)
{
    if (policy == 0)
    {
        return work.renderer->try_submit(plan);
    }

    return work.renderer->try_submit(plan, policy == 1 ? single : chunks, {1, 4, true});
}

/// @brief Nearest-rank percentile, preserving every retained observation.
double quantile(std::vector<double> values, double fraction)
{
    std::ranges::sort(values);
    return values[static_cast<std::size_t>(std::ceil(fraction * double(values.size()))) - 1];
}

/// @brief Always close the census before reporting submission or wait failure.
std::optional<jobs::workloads::allocation_counts>
count_allocations(workload& work, const renderer::frame_plan& plan, executor& single,
                  executor& chunks, std::size_t policy, jobs::job_system& pool)
{
    if (!pool.try_wait_idle().has_value())
    {
        return std::nullopt;
    }

    jobs::workloads::begin_allocation_counting();
    const auto submitted = submit(work, plan, single, chunks, policy);
    const bool completed =
        submitted.has_value() && work.resources->try_wait(*submitted.value_if()).has_value();
    const auto idle = pool.try_wait_idle();
    const auto counts = jobs::workloads::end_allocation_counting();
    if (!completed || !idle.has_value())
    {
        return std::nullopt;
    }

    return counts;
}

/// @brief Drain the optional background traffic before publishing statistics.
bool finish_load(atlas::benchmarks::stream_load& traffic)
{
    streaming::streamer_statistics stats{};
    if (!traffic.finish(stats))
    {
        return false;
    }

    std::cout << "stream_load reads=" << traffic.completed()
              << " bytes_per_read=262144 peak_resident=" << stats.peak_resident_bytes
              << " resident_after=" << stats.resident_bytes << '\n';
    std::cout << "urgent samples=" << traffic.completed() << " p50_us=" << traffic.urgent_us(.5)
              << " p95_us=" << traffic.urgent_us(.95) << " p99_us=" << traffic.urgent_us(.99)
              << '\n';
    return true;
}

/// @brief Establish the serial reference before collecting any samples.
std::optional<std::vector<std::byte>> read_reference(workload& work,
                                                     const renderer::frame_plan& plan)
{
    const auto first = work.renderer->try_submit(plan);
    if (!first.has_value() || !work.resources->try_wait(*first.value_if()).has_value())
    {
        return {};
    }

    auto read = work.resources->try_readback(work.target);
    if (!read.has_value())
    {
        return {};
    }

    return std::move(*read.value_if());
}

/// @brief Emit the raw CPU samples alongside the quantiles for one recording policy.
void print_samples(const char* name, const std::vector<double>& times)
{
    for (std::size_t index = 0; index < times.size(); ++index)
    {
        std::cout << "sample policy=" << name << " index=" << index << " us=" << times[index]
                  << '\n';
    }
}

/// @brief GPU waits and exact readback are outside the CPU submission interval.
bool measure(workload& work, workload_size size, jobs::job_system& pool, bool smoke, bool loaded)
{
    const auto planned = work.frame(size);
    if (!planned.has_value())
    {
        return false;
    }

    const auto& plan = *planned.value_if();
    executor single{pool.dispatcher(), {1, jobs::range_execution::single_task}};
    executor chunks{pool.dispatcher()};
    const auto reference = read_reference(work, plan);
    if (!reference.has_value())
    {
        return false;
    }

    const std::array names{"serial", "single_task", "chunks"};
    std::array<std::vector<double>, 3> times;
    std::array<std::uint32_t, 3> lists{};
    const auto traffic = loaded ? std::make_unique<atlas::benchmarks::stream_load>(pool) : nullptr;
    if (traffic && !traffic->ready())
    {
        return false;
    }

    for (std::size_t frame = 0; frame < (smoke ? 5U : 103U); ++frame)
    {
        for (std::size_t offset = 0; offset < names.size(); ++offset)
        {
            const auto policy = (frame + offset) % names.size();
            if (!work.renderer->try_collect().has_value() ||
                !work.resources->try_collect().has_value())
            {
                return false;
            }

            const auto start = clock_type::now();
            const auto done = submit(work, plan, single, chunks, policy);
            const auto end = clock_type::now();
            if (!done.has_value() || !work.resources->try_wait(*done.value_if()).has_value())
            {
                return false;
            }

            const auto pixels = work.resources->try_readback(work.target);
            if (!pixels.has_value() || *pixels.value_if() != *reference)
            {
                std::cerr << "recording policy readback differs\n";
                return false;
            }

            const auto recorded = work.renderer->try_last_recording();
            if (!recorded.has_value())
            {
                return false;
            }

            lists[policy] = recorded.value_if()->command_lists;
            if (frame >= 3)
            {
                times[policy].push_back(
                    std::chrono::duration<double, std::micro>{end - start}.count());
            }
        }
    }

    if (lists[1] != lists[2])
    {
        std::cerr << "worker recording plans differ\n";
        return false;
    }

    if (traffic && !finish_load(*traffic))
    {
        return false;
    }

    std::cout << "case draws=" << size.draws << " passes=" << size.passes
              << " workers=" << pool.statistics().workers << '\n';
    for (std::size_t policy = 0; policy < names.size(); ++policy)
    {
        const auto measured = count_allocations(work, plan, single, chunks, policy, pool);
        if (!measured)
        {
            return false;
        }

        const auto& allocations = *measured;
        std::cout << "policy name=" << names[policy] << " p50_us=" << quantile(times[policy], .5)
                  << " p95_us=" << quantile(times[policy], .95)
                  << " p99_us=" << quantile(times[policy], .99)
                  << " command_lists=" << lists[policy] << " cpp_requests=" << allocations.calls
                  << " cpp_bytes=" << allocations.requested_bytes << '\n';
        print_samples(names[policy], times[policy]);
    }

    return true;
}
} // namespace

/// @brief Explicitly selected backend and warmed one/four-worker pools with equal draw plans.
int run_range_policy_study(bool warp, bool smoke, bool loaded)
{
    if (!jobs::workloads::verify_allocation_counter())
    {
        std::cerr << "allocation counter verification failed\n";
        return 1;
    }

    renderer::device_options options;
    options.debug = renderer::debug_validation::disabled;
    if (warp)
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
    workload work;
    if (!info.has_value() || !work.initialize(graphics))
    {
        std::cerr << "measurement initialization failed\n";
        return 1;
    }

    std::cout << "renderer_range_policy schema=1 samples=" << (smoke ? 2 : 100)
              << " stream_load=" << loaded << " adapter=" << info.value_if()->adapter_name
              << " compiler=" << ATLAS_BENCHMARK_COMPILER << '\n';
    for (const auto workers : {1U, 4U})
    {
        jobs::job_system pool{workers};
        if (!pool.initialization().has_value())
        {
            std::cerr << "worker initialization failed\n";
            return 1;
        }

        for (const auto size : (smoke ? std::vector<workload_size>{{64, 2}}
                                      : std::vector<workload_size>{{64, 1}, {4096, 1}, {16384, 8}}))
        {
            if (!measure(work, size, pool, smoke, loaded))
            {
                std::cerr << "renderer measurement failed\n";
                return 1;
            }
        }
    }

    return graphics.try_wait_idle().has_value() ? 0 : 1;
}
} // namespace atlas::renderer_jobs::benchmarks
