/** @file @brief Long-label scope costs with disabled and enabled immutable capture policies. */
#include "../jobs/allocation_counter.hpp"
#include "overhead_study.hpp"
#include <atlas/diagnostics/instrumentation.hpp>
#include <chrono>
#include <ostream>
#include <stdexcept>

namespace atlas::jobs_diagnostics::benchmarks
{
/// @brief Measure producer costs separately from scheduler/observer admission and capture storage.
void scope_study(std::ostream& output, bool smoke)
{
    constexpr std::string_view label = "representative-consumer/preparation-and-publication";
    const std::size_t scopes = smoke ? 16 : 10000;
    output << "<job_scope_study schema_version=\"1\" scopes=\"" << scopes << "\">\n";
    for (const bool borrowed : {false, true})
    {
        for (std::size_t iteration = 0; iteration < 21; ++iteration)
        {
            for (std::size_t offset = 0; offset < 2; ++offset)
            {
                const bool enabled = (iteration + offset) % 2 != 0;
                diagnostics::profiling_options options;
                options.enabled = enabled;
                options.max_events = scopes;
                auto owner = std::make_shared<diagnostics::profiler>(options);
                auto& capture = *owner;
                const diagnostics::services destinations{{}, owner};
                const auto wave = [&]
                {
                    for (std::size_t index = 0; index < scopes; ++index)
                    {
                        if (borrowed)
                        {
                            diagnostics::operation_scope scope{destinations, {label, label}};
                        }
                        else
                        {
                            diagnostics::profile_scope scope{capture, label, label};
                        }
                    }
                };
                wave();
                capture.clear();
                const auto start = diagnostics::profiler::clock::now();
                wave();
                const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                    diagnostics::profiler::clock::now() - start)
                                    .count();
                capture.clear();
                jobs::workloads::begin_allocation_counting();
                wave();
                const auto allocations = jobs::workloads::end_allocation_counting();
                const auto stats = capture.statistics();
                const auto expected =
                    enabled && (!borrowed || diagnostics::instrumentation_enabled) ? scopes : 0U;
                if (stats.recorded != expected || stats.dropped || stats.errors)
                {
                    throw std::runtime_error{"Scope study capture lost or invented events"};
                }

                output << "<sample borrowed=\"" << borrowed << "\" enabled=\"" << enabled
                       << "\" elapsed_ns=\"" << ns << "\" calls=\"" << allocations.calls
                       << "\" requested_bytes=\"" << allocations.requested_bytes << "\"/>\n";
            }
        }
    }

    output << "</job_scope_study>\n";
}
} // namespace atlas::jobs_diagnostics::benchmarks
