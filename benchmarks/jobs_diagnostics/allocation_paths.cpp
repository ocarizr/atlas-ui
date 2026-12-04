/** @file @brief Isolated payload binding and task/edge censuses, separate from timing samples. */
#include "../jobs/allocation_counter.hpp"
#include "overhead_study.hpp"
#include <array>
#include <atlas/jobs/job_system.hpp>
#include <ostream>

namespace atlas::jobs_diagnostics::benchmarks
{
namespace
{
constexpr std::size_t count = 64; ///< Reproducible logical operations per isolated census.

/// @brief Emit actual replacement-new requests; totals are not live bytes or process RSS.
void report(std::ostream& output, std::string_view path, jobs::workloads::allocation_counts census)
{
    output << "<path name=\"" << path << "\" calls=\"" << census.calls << "\" requested_bytes=\""
           << census.requested_bytes << "\"/>\n";
}

/// @brief Observe scheduler/edge storage without caller payload or long-label allocations.
void tasks(std::ostream& output, std::string_view kind)
{
    jobs::job_system pool{1};
    std::array<jobs::task_handle, count> handles;
    std::array<jobs::task_handle, count> prerequisites;
    for (auto& input : prerequisites)
    {
        input = pool.dispatcher().fence("prerequisite", {});
    }

    pool.wait_idle();
    jobs::workloads::begin_allocation_counting();
    try
    {
        for (auto& handle : handles)
        {
            if (kind == "root-task")
            {
                handle = pool.dispatcher().fence("root", {});
            }
            else if (kind == "one-edge")
            {
                handle = pool.dispatcher().fence("dependent", std::span{prerequisites}.first(1));
            }
            else
            {
                handle = pool.dispatcher().fence("fan-in", prerequisites);
            }
        }

        pool.wait_idle();
    }
    catch (...)
    {
        (void)jobs::workloads::end_allocation_counting();
        throw;
    }

    const auto census = jobs::workloads::end_allocation_counting();
    for (const auto& task : handles)
    {
        task.wait();
    }

    report(output, kind, census);
}
} // namespace

/// @brief Keep binding independent from admission, then compare zero/one/many prerequisite paths.
void allocation_paths(std::ostream& output)
{
    jobs::workloads::verify_allocation_counter();
    output << "<job_allocation_paths schema_version=\"1\" operations=\"" << count << "\">\n";
    std::array<jobs::detail::task_body, count> bodies;
    jobs::workloads::begin_allocation_counting();
    for (auto& body : bodies)
    {
        body = jobs::detail::bind_job(std::uint64_t{42},
                                      [](jobs::job_context&, std::uint64_t&)
                                      {
                                      });
    }

    const auto binding = jobs::workloads::end_allocation_counting();
    report(output, "payload-binding", binding);
    bodies = {};
    for (const auto kind : {"root-task", "one-edge", "fan-in-64"})
    {
        tasks(output, kind);
    }

    output << "</job_allocation_paths>\n";
}
} // namespace atlas::jobs_diagnostics::benchmarks
