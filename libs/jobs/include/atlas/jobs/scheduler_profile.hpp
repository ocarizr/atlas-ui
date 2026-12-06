/**
 * @file
 * @brief Bounded opt-in cost distributions; intrusive diagnostics, not timing guarantees.
 */
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace atlas::jobs
{
/// @brief Independently measured intervals; nested intervals must not be summed as CPU time.
enum class scheduler_metric : std::uint8_t
{
    lock_wait,           ///< Scheduler mutex acquisition, including condition-wait reacquisition.
    contended_lock_wait, ///< Acquisitions whose initial diagnostic try_lock failed.
    lock_hold,           ///< Scheduler mutex ownership, excluding time parked on a condition.
    task_preparation, ///< Task state, queue entry, labels and options; payload binding precedes it.
    prerequisite_preparation, ///< Prerequisite validation, deduplication and prepared edges.
    admission_validation,     ///< Under-lock parent/cycle/shutdown/identity validation.
    ready_publication,        ///< Mark ready and link into the eligible queue.
    queue_selection,          ///< Weighted shared/affine work selection.
    parent_join,              ///< Child outcome inheritance and parent contribution release.
    completion,               ///< Under-lock terminal publication, trace and successor release.
    count                     ///< Number of independently retained distributions.
};

/// @brief Fixed log2 nanosecond histogram: bucket 0 covers 0..1, bucket n covers 2^n..2^(n+1)-1.
struct duration_distribution
{
    std::uint64_t count{0};      ///< Number of observations, including zero-duration intervals.
    std::uint64_t total_ns{0};   ///< Sum of observed wall durations; may overlap other metrics.
    std::uint64_t maximum_ns{0}; ///< Largest observed interval.
    std::array<std::uint64_t, 64> buckets{}; ///< Bounded counts; percentiles are bucket intervals.
};

/// @brief Concurrent diagnostic observations; stop producers and finish shutdown for stable counts.
/// Disabled profiling returns zero counters and distributions with enabled=false.
struct scheduler_profile_report
{
    /// @brief Histogram/counter allocation bytes, excluding pool control fields and allocator
    /// overhead.
    std::size_t storage_bytes{0};
    bool enabled{false}; ///< Whether optional scheduler cost attribution is enabled.
    /// @brief Wall distributions in scheduler_metric order.
    std::array<duration_distribution, static_cast<std::size_t>(scheduler_metric::count)> metrics{};
    std::uint64_t notify_one{0};   ///< Worker-condition notify_one calls, not awakened threads.
    std::uint64_t notify_all{0};   ///< Worker-condition broadcasts, excluding stop-token wakes.
    std::uint64_t worker_parks{0}; ///< Initially ineligible wait calls, not an OS parking count.
    /// @brief Eligibility checks after condition-wait reacquisition; excludes predicate-only
    /// retries.
    std::uint64_t worker_wake_checks{0};
    std::uint64_t empty_wake_checks{0}; ///< Reevaluations finding no shared or origin-affine work.
    /// @brief Coordinator completion/drain/caller-mailbox broadcasts with registered waiters.
    std::uint64_t coordinator_notify_all{0};
    /// @brief Worker condition-wait invocations, including calls finding work immediately ready.
    std::uint64_t worker_wait_calls{0};
    /// @brief Targeted coordinator condition notify_one calls, not awakened OS threads.
    std::uint64_t coordinator_notify_one{0};
};
} // namespace atlas::jobs
