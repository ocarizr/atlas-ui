/** @file @brief Isolated ownership measurements for service startup and retained streaming waves.
 */
#include "../jobs_diagnostics/memory_counter.hpp"
#include "workload.hpp"
#include <iostream>

namespace atlas::memory::benchmarks
{
namespace
{
using namespace jobs_diagnostics::benchmarks;

/// @brief Close a generation on every return, even if the workload fails.
struct window
{
    std::size_t id = begin_memory_census(); ///< Late releases still belong to this generation.

    ~window()
    {
        pause_memory_census();
    } ///< Stop tagging new requests before reporting.
};

/// @brief Separate cold service ownership from a warmed wave and its retained result leases.
bool census(workload shape, const diagnostics::services& sinks)
{
    const auto budget = shape.bytes * shape.width;
    const window cold;
    memory_snapshot startup{}, first{}, held{}, idle{}, rejected{}, cancelled{};
    allocation_statistics checked{};
    std::size_t generation{};
    {
        session value{shape, true, sinks};
        startup = read_memory_census(cold.id);
        if (!cold.id || !startup.calls || value.statistics().allocation_calls ||
            !value.read_batch() || !value.verify())
        {
            return false;
        }

        first = read_memory_census(cold.id);
        if (!value.release())
        {
            return false;
        }

        pause_memory_census();
        generation = begin_memory_census();
        if (!generation || !value.read_batch() || !value.verify())
        {
            return false;
        }

        held = read_memory_census(generation);
        checked = value.statistics();
        if (!held.calls || checked.live_requested_bytes != budget ||
            checked.peak_requested_bytes != budget || checked.allocation_calls != 2 * shape.width ||
            checked.deallocation_calls != shape.width)
        {
            return false;
        }

        pause_memory_census();
        const auto denial = begin_memory_census();
        if (!denial || !value.reject_extra())
        {
            return false;
        }

        pause_memory_census();
        rejected = read_memory_census(denial);
        if (!value.release())
        {
            return false;
        }

        idle = read_memory_census(generation);
        const auto cancellation = begin_memory_census();
        if (!cancellation || !value.cancel())
        {
            return false;
        }

        pause_memory_census();
        cancelled = read_memory_census(cancellation);
        if (value.statistics().allocation_calls != checked.allocation_calls)
        {
            return false;
        }

        if (!value.read_batch() || !value.drain() ||
            value.statistics().live_requested_bytes != budget || !value.release())
        {
            return false;
        }

        const auto final = value.statistics();
        if (final.allocation_calls != 3 * shape.width ||
            final.deallocation_calls != final.allocation_calls ||
            final.peak_requested_bytes != budget)
        {
            return false;
        }
    }

    const auto retired = read_memory_census(generation);
    const auto destroyed = read_memory_census(cold.id);
    std::cout << shape.bytes << ',' << shape.width << ',' << shape.workers << ','
              << static_cast<bool>(sinks.profile) << ',' << checked.allocation_calls << ','
              << checked.deallocation_calls << ',' << checked.live_requested_bytes << ','
              << checked.peak_requested_bytes << ',' << startup.live << ',' << startup.peak << ','
              << first.peak << ',' << destroyed.live << ',' << held.calls << ',' << held.requested
              << ',' << held.peak << ',' << held.live << ',' << idle.live << ',' << retired.live
              << ',' << rejected.peak << ',' << rejected.live << ',' << cancelled.peak << ','
              << cancelled.live << ',' << memory_observer_header_bytes() << '\n';
    return true;
}
} // namespace
} // namespace atlas::memory::benchmarks

/// @brief Request counts and bytes from different observers can overlap.
int main()
{
    std::puts("bytes,width,workers,profile,payload_calls,payload_frees,payload_live,payload_peak,"
              "startup_live,startup_peak,cold_peak,cold_after_destroy,warm_calls,warm_requested,"
              "warm_peak,warm_held,warm_idle,warm_after_destroy,rejected_peak,rejected_live,"
              "cancelled_peak,cancelled_live,header");
    return atlas::memory::benchmarks::run_cases(atlas::memory::benchmarks::census);
}
