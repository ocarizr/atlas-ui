/** @file @brief Generation-isolated job, retained result and diagnostic storage measurements. */
#include "audit_runtime.hpp"
#include "memory_counter.hpp"
#include <iostream>
#include <sstream>
#include <thread>

namespace atlas::jobs_diagnostics::benchmarks
{
/// @brief Run the separate blocked logger workload.
int audit_backlog();

/// @brief Measure a held fan-out before any leaf may execute and after complete retirement.
struct wave
{
    std::size_t id{}; ///< Generation remains readable after late releases.
    memory_snapshot pending{}, terminal{},
        idle{}; ///< Before release, after join and after handles.

    bool run(runtime& services, scenario mode, std::size_t number)
    {
        id = begin_memory_census();
        if (!id)
        {
            return false;
        }

        {
            diamond work{services.nodes - 2, true};
            const auto admitted = work.submit(services.pool, mode.kind);
            const auto ready = admitted && work.pending();
            const auto stats = services.pool.statistics();
            pending = read_memory_census(id);
            const auto finished = work.finish(services.pool, mode.kind);
            if (!ready || !finished || stats.running != 1 || stats.queued ||
                stats.waiting != services.nodes - 1 ||
                stats.admission_records != services.records || !pending.live ||
                services.pool.statistics().admission_records != services.records)
            {
                return false;
            }

            terminal = read_memory_census(id);
        }
        pause_memory_census();
        idle = read_memory_census(id);
#if defined(_WIN64) && defined(NDEBUG) && _ITERATOR_DEBUG_LEVEL == 0
        // Fixed short labels and at most 256 extra payload bytes per leaf. See jobs_memory_audit.
        constexpr std::size_t bytes_per_record = 512;
        if (idle.peak > bytes_per_record * services.records)
        {
            std::fprintf(stderr, "Peak %zu exceeds %zu bytes for %zu records\n", idle.peak,
                         bytes_per_record * services.records, services.records);
            return false;
        }
#endif
        return services.verify(number);
    } ///< Open the gate and drain even when submission or the checkpoint fails.
};

/// @brief Separate serialized output length from simultaneous export requests.
struct export_counts
{
    std::size_t bytes{}; ///< Complete JSON document.
    std::size_t peak{};  ///< Includes export scratch and stream capacity.
};

/// @brief Attribute the output stream and export temporaries separately from event storage.
bool export_trace(diagnostics::profiler& profile, export_counts& trace)
{
    const auto id = begin_memory_census();
    if (!id)
    {
        return false;
    }

    {
        std::ostringstream output;
        if (!profile.write_chrome_trace(output))
        {
            return false;
        }

        trace.bytes = output.view().size();
    }
    pause_memory_census();
    const auto counts = read_memory_census(id);
    trace.peak = counts.peak;
    return trace.bytes && !counts.live && counts.calls == counts.frees;
}

/// @brief Distinguish one-time registration from a repeated wave on the same runtime.
bool measure_ownership(scenario mode, std::size_t width, std::array<std::size_t, 3>& generations)
{
    const auto setup = begin_memory_census();
    wave cold, warm;
    export_counts trace;
    std::size_t labels{};
    memory_snapshot fixed{};
    {
        runtime services{mode, width};
        pause_memory_census();
        fixed = read_memory_census(setup);
        if (!setup || !fixed.live || !services.pool.initialization().has_value() ||
            !cold.run(services, mode, 1))
        {
            return false;
        }

        if (services.profile)
        {
            services.profile->clear();
        }

        if (!warm.run(services, mode, 2) || warm.idle.live)
        {
            return false;
        }

        if (services.profile)
        {
            labels = services.profile->statistics().string_bytes;
            if (!export_trace(*services.profile, trace))
            {
                return false;
            }

            services.profile->clear();
            if (services.profile->statistics().string_bytes ||
                services.profile->statistics().recorded)
            {
                return false;
            }
        }

        if (!services.pool.try_shutdown().has_value())
        {
            return false;
        }
    }
    generations = {setup, cold.id, warm.id};
    std::cout << mode.name << ',' << width << ',' << fixed.live << ',' << fixed.peak << ','
              << cold.idle.peak << ',' << cold.idle.live << ',' << warm.idle.calls << ','
              << warm.idle.frees << ',' << warm.idle.requested << ',' << warm.idle.peak << ','
              << warm.pending.live << ',' << warm.terminal.live << ',' << warm.idle.live << ','
              << labels << ',' << trace.bytes << ',' << trace.peak << ','
              << read_memory_census(setup).live << ',' << read_memory_census(cold.id).live << '\n';
    return true;
}

/// @brief Origin mailbox registration and the scheduler weak pointer can outlive the pool.
bool audit_origin(scenario mode, std::size_t width)
{
    std::array<std::size_t, 3> generations{};
    bool passed = false;
    std::thread origin{[&]
                       {
                           passed = measure_ownership(mode, width, generations);
                           pause_memory_census();
                       }};
    origin.join();
    for (const auto id : generations)
    {
        const auto retired = read_memory_census(id);
        if (retired.live || retired.calls != retired.frees)
        {
            std::fprintf(stderr, "After origin exit: %zu bytes, %zu allocations, %zu frees\n",
                         retired.live, retired.calls, retired.frees);
            return false;
        }
    }

    return passed;
}
} // namespace atlas::jobs_diagnostics::benchmarks

/// @brief Keep the allocation observer isolated from the latency executable.
int main(int argc, char** argv)
{
    using namespace atlas::jobs_diagnostics::benchmarks;
    if (argc == 2 && std::string_view{argv[1]} == "--backlog")
    {
        return audit_backlog();
    }

    if (argc != 1)
    {
        return 2;
    }

    std::puts(
        "case,width,setup_live,setup_peak,cold_peak,cold_idle,warm_calls,warm_frees,warm_requested,"
        "warm_peak,pending,terminal,idle,labels,export_bytes,export_peak,setup_after_pool,"
        "cold_after_pool");
    const auto result = run_matrix(audit_origin);
    pause_memory_census();
    return result;
}
