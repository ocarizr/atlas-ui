/** @file @brief Release generation latency and requested-memory comparison with explicit cells. */
#include "../jobs/allocation_counter.hpp"
#include "generation_workload.hpp"
#include <atlas/jobs/job_system.hpp>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>

namespace atlas::ui_content::benchmarks
{
namespace
{
using clock_type = std::chrono::steady_clock; ///< Monotonic owner wall time.

/// @brief Reject count, heterogeneous geometry or painter differences after every update.
bool check(const workload& generated, const workload& reference)
{
    const auto actual = generated.cells();
    const auto expected = reference.cells();
    if (actual.size() != expected.size() || generated.tree.size() != reference.tree.size() ||
        generated.packet.quads().size() != reference.packet.quads().size())
    {
        std::cerr << "generation count/paint mismatch" << "\n";
        return false;
    }

    for (std::size_t i = 0; i < actual.size(); ++i)
    {
        const auto a = generated.geometry.find(actual[i]);
        const auto b = reference.geometry.find(expected[i]);
        if (!a || !b)
        {
            std::cerr << "generation geometry target missing" << "\n";
            return false;
        }

        if (a->bounds != b->bounds)
        {
            std::cerr << "generation geometry mismatch" << "\n";
            return false;
        }
    }

    const auto a = generated.packet.quads();
    const auto b = reference.packet.quads();
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if (a[i].bounds != b[i].bounds || a[i].vertices != b[i].vertices ||
            a[i].clip != b[i].clip || a[i].material != b[i].material)
        {
            std::cerr << "generation painter mismatch" << "\n";
            return false;
        }
    }

    return true;
}

/// @brief Report nearest-rank latency without a timing-based pass threshold.
double percentile(std::vector<double> values, double fraction)
{
    std::ranges::sort(values);
    return values[static_cast<std::size_t>(
                      std::ceil(fraction * static_cast<double>(values.size()))) -
                  1];
}

/// @brief Compare independent policies and require complete PMR release after teardown.
bool run(const jobs::job_dispatcher& workers, std::size_t count, change kind, std::size_t samples)
{
    std::array<std::shared_ptr<ui::benchmarks::probe_resource>, 2> resources;
    {
        const auto setup_begin = clock_type::now();
        workload generated{workers, count, true};
        const auto setup_middle = clock_type::now();
        workload authored{workers, count, false};
        const auto setup_end = clock_type::now();
        resources = {generated.memory, authored.memory};
        if (!generated.ready || !authored.ready || !check(generated, authored))
        {
            return false;
        }

        std::array<std::vector<double>, 2> times;
        std::array<jobs::workloads::allocation_counts, 2> allocations{};
        std::array<workload*, 2> cases{&generated, &authored};
        for (auto* value : cases)
        {
            value->memory->reset();
        }

        for (std::size_t i = 0; i < samples + 5; ++i)
        {
            for (std::size_t mode = 0; mode < cases.size(); ++mode)
            {
                auto& value = *cases[mode];
                jobs::workloads::begin_allocation_counting();
                const auto begin = clock_type::now();
                const bool prepared = value.update_source(i + 2, kind) && value.prepare(i + 2);
                const auto end = clock_type::now();
                const auto census = jobs::workloads::end_allocation_counting();
                if (!prepared)
                {
                    return false;
                }

                if (i >= 5)
                {
                    times[mode].push_back(
                        std::chrono::duration<double, std::micro>(end - begin).count());
                    allocations[mode].calls += census.calls;
                    allocations[mode].requested_bytes += census.requested_bytes;
                }
            }

            if (!generated.ready || !authored.ready || !check(generated, authored))
            {
                return false;
            }
        }

        for (std::size_t mode = 0; mode < cases.size(); ++mode)
        {
            const auto& value = *cases[mode];
            std::cout << "{\"records\":" << count << ",\"mode\":\""
                      << (mode ? "explicit" : "generated") << "\",\"change\":\""
                      << (kind == change::fields    ? "fields"
                          : kind == change::reorder ? "reorder"
                                                    : "replacement")
                      << "\",\"samples\":" << samples << ",\"realized\":" << value.cells().size()
                      << ",\"live_nodes\":" << value.tree.size()
                      << ",\"source_subscriptions\":" << (mode ? 0 : 1)
                      << ",\"resource_leases\":0,\"setup_us\":"
                      << std::chrono::duration<double, std::micro>(
                             mode ? setup_end - setup_middle : setup_middle - setup_begin)
                             .count()
                      << ",\"p50_us\":" << percentile(times[mode], .5)
                      << ",\"p95_us\":" << percentile(times[mode], .95)
                      << ",\"p99_us\":" << percentile(times[mode], .99)
                      << ",\"pmr_live_bytes\":" << value.memory->live.load()
                      << ",\"pmr_peak_bytes\":" << value.memory->peak.load()
                      << ",\"cpp_allocation_calls\":" << allocations[mode].calls
                      << ",\"cpp_requested_bytes\":" << allocations[mode].requested_bytes << "}\n";
        }
    }
    for (const auto& resource : resources)
    {
        if (resource->live.load() != 0)
        {
            std::cerr << "generation benchmark retained PMR bytes after teardown" << "\n";
            return false;
        }
    }

    return true;
}
} // namespace
} // namespace atlas::ui_content::benchmarks

/// @brief Run deterministic workload sizes and mutations; smoke retains all parity checks.
int main(int argc, char** argv)
{
    const bool smoke = argc == 2 && std::string_view{argv[1]} == "--smoke";
    if (argc > 1 && !smoke)
    {
        std::cerr << "usage: atlas_ui_generation_benchmark [--smoke]" << "\n";
        return 1;
    }

    if (!atlas::jobs::workloads::verify_allocation_counter())
    {
        return 1;
    }

    atlas::jobs::job_system jobs{4};
    using namespace atlas::ui_content::benchmarks;
    if (!run_virtual_generation(jobs.dispatcher(), smoke))
    {
        return 1;
    }

    for (const auto count :
         {std::size_t{0}, std::size_t{5}, std::size_t{10}, std::size_t{128}, admitted_maximum})
    {
        for (const auto kind : {change::fields, change::reorder, change::replacement})
        {
            if (!run(jobs.dispatcher(), count, kind, smoke ? 2 : 100))
            {
                return 1;
            }
        }
    }

    return 0;
}
