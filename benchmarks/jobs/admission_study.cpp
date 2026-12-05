/**
 * @file
 * @brief Concurrent admission latency and fixed-size metadata allocation bounds.
 */

#include "admission_study.hpp"
#include "allocation_counter.hpp"

#include <atlas/jobs/job_system.hpp>

#include <algorithm>
#include <array>
#include <barrier>
#include <chrono>
#include <optional>
#include <ostream>
#include <thread>
#include <vector>

namespace atlas::jobs::workloads
{
namespace
{
/// @brief Monotonic source for admission timing.
using clock = std::chrono::steady_clock;
/// @brief Match the four-producer allocation baseline's total task count.
constexpr std::size_t attempts = 1024;

/// @brief Measure simultaneous producers retaining every accepted empty task result.
void sample(std::ostream& output, std::size_t capacity, std::size_t producer_count)
{
    job_system_options options;
    options.worker_count = 4;
    options.max_admission_records = capacity;
    job_system runtime{options};
    /// @brief Indexed results retained until the end of each recovery wave.
    std::vector<std::optional<task_handle>> retained(attempts);
    /// @brief One nanosecond sample per producer attempt.
    std::vector<long long> latencies(attempts);
    std::barrier start{static_cast<std::ptrdiff_t>(producer_count + 1)};
    std::barrier finish{static_cast<std::ptrdiff_t>(producer_count + 1)};
    std::vector<std::jthread> producers;
    producers.reserve(producer_count);
    for (std::size_t producer = 0; producer < producer_count; ++producer)
    {
        producers.emplace_back(
            [&, producer]
            {
                for (int wave = -1; wave < 3; ++wave)
                {
                    start.arrive_and_wait();
                    for (std::size_t index = producer; index < attempts; index += producer_count)
                    {
                        const auto begin = clock::now();
                        try
                        {
                            retained[index] = runtime.dispatcher().fence("root", {});
                        }
                        catch (const job_capacity_exceeded&)
                        {
                            retained[index].reset();
                        }

                        latencies[index] = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                               clock::now() - begin)
                                               .count();
                    }

                    finish.arrive_and_wait();
                }
            });
    }

    // Persistent producers and workers: one warmup, then three recovery waves.
    bool valid = true;
    for (int wave = -1; wave < 3; ++wave)
    {
        const auto begin = clock::now();
        start.arrive_and_wait();
        finish.arrive_and_wait();
        const auto elapsed = std::chrono::duration<double>(clock::now() - begin).count();
        runtime.wait_idle();
        const auto accepted =
            std::count_if(retained.begin(), retained.end(),
                          [](const auto& task)
                          {
                              return task && task->status() == job_status::succeeded;
                          });
        const auto expected = capacity ? std::min(capacity, attempts) : attempts;
        if (static_cast<std::size_t>(accepted) != expected)
        {
            valid = false;
        }

        std::sort(latencies.begin(), latencies.end());
        if (wave >= 0)
        {
            output << "  <sample capacity=\"" << capacity << "\" producers=\"" << producer_count
                   << "\" wave=\"" << wave << "\" accepted=\"" << accepted
                   << "\" attempts_per_second=\"" << static_cast<double>(attempts) / elapsed
                   << "\" p50_ns=\"" << latencies[attempts / 2] << "\" p95_ns=\""
                   << latencies[attempts * 95 / 100] << "\" p99_ns=\""
                   << latencies[attempts * 99 / 100] << "\" peak_records=\""
                   << runtime.statistics().admission_peak << "\"/>\n";
        }

        retained.assign(attempts, {});
        if (runtime.statistics().admission_records != 0)
        {
            valid = false;
        }
    }

    producers.clear();
    if (!valid)
    {
        throw std::runtime_error{"Admission study lost work or retained records after recovery"};
    }
}

/// @brief Bound fixed-size empty-task requested bytes and prove rejection prepares no records.
void census(std::ostream& output, std::size_t capacity)
{
    job_system_options options;
    options.max_admission_records = capacity;
    job_system runtime{options};
    runtime.dispatcher().fence("warmup", {}).wait();
    runtime.wait_idle();
    /// @brief Preallocated result storage excluded from the allocation census.
    std::vector<task_handle> retained(capacity);
    begin_allocation_counting();
    for (auto& task : retained)
    {
        task = runtime.dispatcher().fence("root", {});
    }

    runtime.wait_idle();
    const auto fill = end_allocation_counting();
    std::size_t rejections = 0;
    begin_allocation_counting();
    for (std::size_t index = 0; index < attempts; ++index)
    {
        try
        {
            runtime.dispatcher().fence("rejected", {});
            throw std::runtime_error{"Admission study exceeded capacity"};
        }
        catch (const job_capacity_exceeded&)
        {
            ++rejections;
        }
    }

    const auto reject = end_allocation_counting();
    output << "  <census capacity=\"" << capacity << "\" fill_requests=\"" << fill.calls
           << "\" fill_requested_bytes=\"" << fill.requested_bytes << "\" reject_attempts=\""
           << attempts << "\" reject_requests=\"" << reject.calls << "\" reject_requested_bytes=\""
           << reject.requested_bytes << "\"/>\n";
    const auto stats = runtime.statistics();
    if (stats.admission_peak != capacity || stats.admission_records != capacity ||
        stats.submitted != capacity + 1 || rejections != attempts)
    {
        throw std::runtime_error{"Admission rejection changed retained scheduler storage"};
    }
}
} // namespace

/// @brief Emit raw samples; allocation instrumentation is disabled during latency measurements.
void write_admission_study(std::ostream& output, bool smoke)
{
    verify_allocation_counter();
    output << "<job_admission_study compiler=\"" << ATLAS_BENCHMARK_COMPILER
           << "\" configuration=\"" << ATLAS_BENCHMARK_CONFIGURATION << "\" hardware_threads=\""
           << std::thread::hardware_concurrency() << "\" attempts=\"" << attempts << "\">\n";
    const int repetitions = smoke ? 1 : 7;
    for (int repetition = 0; repetition < repetitions; ++repetition)
    {
        for (const auto producers : {1U, 4U})
        {
            std::array capacities{0U, 4096U, 1024U, 64U};
            if (repetition % 2)
            {
                std::reverse(capacities.begin(), capacities.end());
            }

            for (const auto capacity : capacities)
            {
                sample(output, capacity, producers);
            }
        }
    }

    census(output, 64);
    census(output, 1024);
    output << "</job_admission_study>\n";
}
} // namespace atlas::jobs::workloads
