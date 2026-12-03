/**
 * @file
 * @brief Direct-task allocation census separated from wall-duration samples.
 */
#include "allocation_study.hpp"
#include "allocation_counter.hpp"

#include <atlas/jobs/job_system.hpp>

#include <array>
#include <chrono>
#include <ostream>
#include <thread>
#include <vector>

namespace atlas::jobs::workloads
{
namespace
{
/// @brief Batch shape with stable dependency order and explicit producer concurrency.
struct study_case
{
    /// @brief Report label identifying this submission topology.
    const char* name;
    /// @brief Submit on the caller for one producer, or on four joined coordinator threads.
    std::size_t producers;
    /// @brief Whether each producer submits a linear dependency chain.
    bool chain;
};

/// @brief Submit empty-body work, validate every result and release retained handles after idle.
void batch(job_system& runtime, const study_case& scenario)
{
    constexpr std::size_t tasks_per_producer = 256;
    std::vector<task_handle> retained(tasks_per_producer * scenario.producers);
    const auto submit = [&](std::size_t producer)
    {
        const auto jobs = runtime.dispatcher();
        const auto offset = producer * tasks_per_producer;
        for (std::size_t index = 0; index < tasks_per_producer; ++index)
        {
            const auto body = [](job_context&)
            {
            };
            retained[offset + index] = scenario.chain && index != 0
                                           ? jobs.after(retained[offset + index - 1], "chain", body)
                                           : jobs.run("root", body);
        }
    };
    if (scenario.producers == 1)
    {
        submit(0);
    }
    else
    {
        std::vector<std::jthread> producers;
        producers.reserve(scenario.producers);
        for (std::size_t index = 0; index < scenario.producers; ++index)
        {
            producers.emplace_back(submit, index);
        }
    }

    for (const auto& task : retained)
    {
        task.wait();
        if (task.status() != job_status::succeeded)
        {
            throw std::runtime_error{"Allocation study task failed"};
        }
    }

    runtime.wait_idle();
}
} // namespace

/// @brief Emit fixed short-task samples with counting disabled during duration measurements.
void write_allocation_study(std::ostream& output)
{
    verify_allocation_counter();
    output << "<job_allocation_study schema_version=\"1\" compiler=\"" << ATLAS_BENCHMARK_COMPILER
           << "\" configuration=\"" << ATLAS_BENCHMARK_CONFIGURATION << "\" hardware_threads=\""
           << std::thread::hardware_concurrency() << "\" job_sanitizer=\"" << ATLAS_JOBS_SANITIZER
           << "\" tasks_per_producer=\"256\">\n";
    constexpr std::array cases{study_case{"roots", 1, false}, study_case{"chains", 1, true},
                               study_case{"competing_roots", 4, false},
                               study_case{"competing_chains", 4, true}};
    for (const auto workers : {1U, 4U})
    {
        for (const auto& scenario : cases)
        {
            job_system runtime{workers};
            batch(runtime, scenario);
            for (unsigned sample = 0; sample < 7; ++sample)
            {
                const auto start = std::chrono::steady_clock::now();
                batch(runtime, scenario);
                const auto duration = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - start);
                begin_allocation_counting();
                allocation_counts allocations{};
                try
                {
                    batch(runtime, scenario);
                    allocations = end_allocation_counting();
                }
                catch (...)
                {
                    (void)end_allocation_counting();
                    throw;
                }

                output << "<sample case=\"" << scenario.name << "\" workers=\"" << workers
                       << "\" producers=\"" << scenario.producers << "\" index=\"" << sample
                       << "\" elapsed_ns=\"" << duration.count() << "\" allocation_calls=\""
                       << allocations.calls << "\" requested_bytes=\""
                       << allocations.requested_bytes << "\"/>\n";
            }
        }
    }

    output << "</job_allocation_study>\n";
}
} // namespace atlas::jobs::workloads
