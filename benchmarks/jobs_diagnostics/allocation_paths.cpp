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
bool tasks(std::ostream& output, std::string_view kind)
{
    jobs::job_system pool{1};
    if (!pool.initialization().has_value())
    {
        return false;
    }

    std::array<jobs::task_handle, count> handles;
    std::array<jobs::task_handle, count> prerequisites;
    for (auto& input : prerequisites)
    {
        input = pool.dispatcher().try_fence("prerequisite", {});
        if (!input.admission().has_value())
        {
            return false;
        }
    }

    if (!pool.try_wait_idle().has_value())
    {
        return false;
    }

    jobs::workloads::begin_allocation_counting();
    for (auto& handle : handles)
    {
        if (kind == "root-task")
        {
            handle = pool.dispatcher().try_fence("root", {});
        }
        else if (kind == "one-edge")
        {
            handle = pool.dispatcher().try_fence("dependent", std::span{prerequisites}.first(1));
        }
        else
        {
            handle = pool.dispatcher().try_fence("fan-in", prerequisites);
        }
    }

    const auto idle = pool.try_wait_idle();
    const auto census = jobs::workloads::end_allocation_counting();
    if (!idle.has_value())
    {
        return false;
    }

    for (const auto& task : handles)
    {
        if (!task.wait_result().has_value())
        {
            return false;
        }
    }

    report(output, kind, census);
    return output.good();
}
} // namespace

/// @brief Keep binding independent from admission, then compare zero/one/many prerequisite paths.
bool allocation_paths(std::ostream& output)
{
    if (!jobs::workloads::verify_allocation_counter())
    {
        return false;
    }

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
        if (!tasks(output, kind))
        {
            return false;
        }
    }

    output << "</job_allocation_paths>\n";
    return output.good();
}
} // namespace atlas::jobs_diagnostics::benchmarks
