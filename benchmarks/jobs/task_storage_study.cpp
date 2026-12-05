/** @file @brief Task storage timings and separate allocation censuses over retained results. */
#include "task_storage_study.hpp"
#include "task_storage_producers.hpp"
#include <array>
#include <ostream>

namespace atlas::jobs::workloads
{
/// @brief Emit checked samples for roots, single-predecessor chains and registered callbacks.
void write_task_storage_study(std::ostream& output, bool smoke)
{
    verify_allocation_counter();
    output << "<job_task_storage_study schema_version=\"1\" compiler=\"" << ATLAS_BENCHMARK_COMPILER
           << "\" configuration=\"" << ATLAS_BENCHMARK_CONFIGURATION << "\" job_sanitizer=\""
           << ATLAS_JOBS_SANITIZER << "\" tasks_per_producer=\"" << storage_detail::tasks
           << "\" hardware_threads=\"" << std::thread::hardware_concurrency() << "\">\n";
    constexpr std::array names{"roots", "chain", "callbacks"};
    for (const auto workers : {1U, 4U})
    {
        for (const auto count : {1U, 4U})
        {
            for (const auto rounds : {0U, 128U})
            {
                for (std::size_t kind = 0; kind < names.size(); ++kind)
                {
                    storage_detail::producers origins{
                        {workers, count, rounds, static_cast<storage_detail::topology>(kind)}};
                    for (int warmup = 0; warmup < 3; ++warmup)
                    {
                        (void)origins.wave();
                    }

                    output << " <case topology=\"" << names[kind] << "\" workers=\"" << workers
                           << "\" producers=\"" << count << "\" rounds=\"" << rounds << "\">\n";
                    for (int sample = 0; sample < (smoke ? 2 : 100); ++sample)
                    {
                        const auto result = origins.wave();
                        output << "  <sample elapsed_ns=\"" << result.elapsed
                               << "\" submission_ns=\"" << result.submission << "\"/>\n";
                    }

                    const auto census = origins.wave(true).allocations;
                    output << "  <census requests=\"" << census.calls << "\" requested_bytes=\""
                           << census.requested_bytes << "\"/>\n </case>\n";
                }
            }
        }
    }

    output << "</job_task_storage_study>\n";
}
} // namespace atlas::jobs::workloads
