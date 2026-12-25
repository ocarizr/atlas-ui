/** @file @brief Warm worker/producer timing, equivalent output and untimed allocation accounting.
 */
#include "overhead_study.hpp"
#include "../jobs/allocation_counter.hpp"
#include "producer_workload.hpp"
#include <algorithm>
#include <array>
#include <atlas/diagnostics/logging.hpp>
#include <atlas/diagnostics/profiling.hpp>
#include <atlas/diagnostics/services.hpp>
#include <atlas/jobs/job_system.hpp>
#include <atlas/jobs/scheduler_profile.hpp>
#include <atlas/jobs_diagnostics/observer.hpp>
#include <barrier>
#include <chrono>
#include <ostream>
#include <thread>

namespace atlas::jobs_diagnostics::benchmarks
{
namespace
{
using clock = std::chrono::steady_clock; ///< Coordinator wall time, not CPU utilization.
using detail::producers;                 ///< Persistent coordinator-independent batch clients.
using detail::tasks_per_producer;        ///< Fixed logical work per producer.

/// @brief Synchronous in-memory logging destination excludes physical storage and backend startup.
class sink final : public diagnostics::log_output
{
  public:
    bool append(std::string_view) noexcept override
    {
        return true;
    } ///< Logger serialization is included; no external I/O.

    bool flush() noexcept override
    {
        return true;
    } ///< No buffered data remains in this counting-free destination.
};

/// @brief Separate callback delivery overhead from logger/profiler work.
class empty_observer final : public jobs::job_observer
{
  public:
    void completed(const jobs::task_event&) noexcept override
    {
    } ///< Finite no-op terminal observer.
};

/// @brief Fixed case identity avoids swapping the workload and sampling parameters.
struct study_case
{
    std::string_view mode; ///< Instrumentation destination or disabled reference.
    std::size_t workers;   ///< Persistent CPU workers.
    std::size_t count;     ///< Persistent submitting producers.
    std::size_t rounds;    ///< Useful arithmetic work per callback.
    std::size_t samples;   ///< Measured batches after warmup.
};

/// @brief Serialize diagnostic distributions outside all timed/census intervals.
void report_workers_and_metrics(std::ostream& out, const jobs::job_trace_report& native,
                                const jobs::scheduler_profile_report& profile)
{
    for (std::size_t worker = 0; worker < native.worker_count; ++worker)
    {
        std::size_t tasks = 0;
        std::chrono::nanoseconds callbacks{};
        for (const auto& task : native.tasks)
        {
            if (!task.caller_thread && task.worker_index == worker)
            {
                ++tasks;
                callbacks += task.body_finished - task.started;
            }
        }

        out << "<worker index=\"" << worker << "\" tasks=\"" << tasks << "\" callback_ns=\""
            << callbacks.count() << "\"/>\n";
    }

    for (std::size_t index = 0; index < profile.metrics.size(); ++index)
    {
        const auto& metric = profile.metrics[index];
        out << "<metric index=\"" << index << "\" count=\"" << metric.count << "\" total_ns=\""
            << metric.total_ns << "\" max_ns=\"" << metric.maximum_ns << "\">";
        for (std::size_t bucket = 0; bucket < metric.buckets.size(); ++bucket)
        {
            out << "<bucket index=\"" << bucket << "\" count=\"" << metric.buckets[bucket]
                << "\"/>";
        }

        out << "</metric>\n";
    }
}

/// @brief Discard three warmups and publish only completed producer waves.
bool measure_samples(std::ostream& out, producers& clients, diagnostics::profiler& capture,
                     std::size_t samples)
{
    for (std::size_t index = 0; index < samples + 3; ++index)
    {
        capture.clear();
        const auto wave = clients.wave();
        if (!wave.has_value())
        {
            return false;
        }

        const auto [elapsed, submission] = *wave.value_if();
        if (index >= 3)
        {
            out << "<sample elapsed_ns=\"" << elapsed << "\" submission_ns=\"" << submission
                << "\"/>\n";
        }
    }

    return true;
}

/// @brief One configuration with persistent workers/producers, warmup and an untimed census.
bool run(std::ostream& out, study_case configuration)
{
    const auto [mode, workers, count, rounds, samples] = configuration;
    diagnostics::profiling_options capture_options;
    capture_options.enabled = mode != "capture-disabled";
    capture_options.max_events = mode == "capture-saturated" ? 8 : 2048;
    const auto capture = std::make_shared<diagnostics::profiler>(capture_options);
    diagnostics::logging_options logging;
    logging.asynchronous = mode == "log-async";
    logging.level = (mode == "log-enabled" || mode == "log-async") ? diagnostics::log_level::debug
                                                                   : diagnostics::log_level::off;
    const auto log = std::make_shared<diagnostics::logger>(logging, std::make_shared<sink>());
    jobs::job_system_options options;
    options.worker_count = workers;
#ifndef ATLAS_OVERHEAD_BASELINE
    options.profile_scheduler = mode == "scheduler";
#endif
    options.trace_capacity = mode == "native" ? (samples + 4) * count * tasks_per_producer : 0;
    if (mode.starts_with("capture"))
    {
        options.observer = make_observer({}, capture);
    }
    else if (mode.starts_with("log"))
    {
        options.observer = make_observer(log, {});
    }
    else if (mode == "observer")
    {
        options.observer = std::make_shared<empty_observer>();
    }

    const auto startup = clock::now();
    jobs::job_system pool{options};
    producers clients{pool, {count, rounds}, mode == "log-async" ? log.get() : nullptr};
    const auto startup_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - startup).count();
    out << "<case mode=\"" << mode << "\" workers=\"" << workers << "\" producers=\"" << count
        << "\" rounds=\"" << rounds << "\" tasks=\"" << count * tasks_per_producer
        << "\" startup_ns=\"" << startup_ns << "\">\n";
    if (!measure_samples(out, clients, *capture, samples))
    {
        return false;
    }

    capture->clear();
    jobs::workloads::begin_allocation_counting();
    const auto census = clients.wave();
    const auto allocations = jobs::workloads::end_allocation_counting();
    if (!census.has_value())
    {
        return false;
    }

    const auto stats = capture->statistics();
    const auto logging_stats = log->statistics();
    const auto native = pool.trace_report();
    if (!pool.try_shutdown().has_value())
    {
        return false;
    }

#ifdef ATLAS_OVERHEAD_BASELINE
    const jobs::scheduler_profile_report profile{};
#else
    const auto profile = pool.profile_report();
#endif
#ifdef ATLAS_OVERHEAD_BASELINE
    const auto record_bytes = options.trace_capacity * sizeof(jobs::task_trace);
#else
    const auto record_bytes = native.runtime_record_bytes;
#endif
    out << "<census calls=\"" << allocations.calls << "\" requested_bytes=\""
        << allocations.requested_bytes << "\" capture_events=\"" << stats.recorded
        << "\" capture_strings=\"" << stats.string_bytes << "\" capture_dropped=\"" << stats.dropped
        << "\" capture_errors=\"" << stats.errors << "\" notify_all=\"" << profile.notify_all
        << "\" notify_one=\"" << profile.notify_one << "\" parks=\"" << profile.worker_parks
        << "\" worker_wait_calls=\"" << profile.worker_wait_calls << "\" coordinator_notify_all=\""
        << profile.coordinator_notify_all << "\" coordinator_notify_one=\""
        << profile.coordinator_notify_one << "\" wake_checks=\"" << profile.worker_wake_checks
        << "\" empty_checks=\"" << profile.empty_wake_checks << "\" log_dropped=\""
        << logging_stats.dropped << "\" log_errors=\"" << logging_stats.errors
        << "\" native_records=\"" << native.tasks.size() << "\" profile_storage_bytes=\""
        << profile.storage_bytes << "\" native_record_bytes=\"" << record_bytes
        << "\" native_dropped=\"" << native.dropped << "\" native_pending=\"" << native.pending
        << "\"/>\n";
    report_workers_and_metrics(out, native, profile);

    if (stats.errors || logging_stats.errors || logging_stats.dropped || native.dropped ||
        native.pending || !pool.sanitizer_report().diagnostics.empty())
    {
        return false;
    }

    out << "</case>\n";
    return out.good();
}
} // namespace

/// @brief Rotate mode order by configuration; retain all samples and make no CI speed assertions.
bool overhead_study(std::ostream& output, bool smoke)
{
    if (!jobs::workloads::verify_allocation_counter())
    {
        return false;
    }

    output << "<job_overhead_study schema_version=\"1\" compiler=\"" << ATLAS_OVERHEAD_COMPILER
           << "\" configuration=\"" << ATLAS_OVERHEAD_CONFIGURATION << "\" profiling_compiled=\""
           << diagnostics::instrumentation_enabled << "\" jobs_checker=\"" << ATLAS_JOBS_SANITIZER
           << "\" samples=\"" << (smoke ? 1 : 100) << "\" warmups=\"3\" hardware_threads=\""
           << std::thread::hardware_concurrency() << "\">\n";
    std::array modes{"log-async",    "none",        "observer",         "capture-disabled",
                     "log-filtered", "log-enabled", "capture-complete", "capture-saturated",
                     "native",       "scheduler"};
    for (const auto workers : {1U, 4U})
    {
        for (const auto count : {1U, 4U})
        {
            for (const auto rounds : {0U, 128U})
            {
                for (const auto mode : modes)
                {
                    if (!run(output, {mode, workers, count, rounds, smoke ? 1U : 100U}))
                    {
                        return false;
                    }
                }

                std::rotate(modes.begin(), modes.begin() + 1, modes.end());
            }
        }
    }

    output << "</job_overhead_study>\n";
    return output.good();
}
} // namespace atlas::jobs_diagnostics::benchmarks
