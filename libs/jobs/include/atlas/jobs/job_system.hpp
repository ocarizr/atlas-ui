/**
 * @file
 * @brief Shared worker-pool lifecycle, coordinator waits and aggregate observation.
 */

#pragma once

#include <atlas/jobs/job_dispatcher.hpp>
#include <atlas/jobs/job_graph.hpp>
#include <atlas/jobs/job_observer.hpp>
#include <atlas/jobs/scheduler_profile.hpp>

#include <array>
#include <cstddef>
#include <functional>
#include <limits>
#include <memory>

namespace atlas::jobs
{
namespace detail
{
struct independent_state; ///< Shared immutable outcome after publication.
}

/// @brief Composition-root worker, scratch, admission, access-checking and observation policy.
struct job_system_options
{
    /// @brief Configured persistent worker count; must be positive.
    std::size_t worker_count{1};
    /// @brief Declared-access checker configuration/state; disabled checking does not remove basic
    /// contracts.
    job_sanitizer_options sanitizer;
    /// @brief Per-task scratch block size, byte budget and borrowed upstream allocator.
    scratch_options scratch;
    /// @brief Maximum direct-task trace records captured during this runtime; zero disables
    /// tracing.
    std::size_t trace_capacity{0};
    /// @brief Optional retained terminal observer; source publication precedes delivery, but
    /// idle/shutdown drains it.
    std::shared_ptr<job_observer> observer;
    /// @brief Shared task/result/dependency record limit; zero preserves unlimited admission.
    ///
    /// A direct task costs one record, plus one per supplied prerequisite and one for an
    /// attached parent join. Graphs cost max(1, nodes) plus unique edges. All priorities and
    /// notification clients share the limit. Reservations survive completion while results
    /// or dependency/join markers retain storage. This is not a byte budget for client payloads.
    std::size_t max_admission_records{0};
    /// @brief Intrusive fixed-histogram scheduler attribution; disabled by default.
    bool profile_scheduler{false};
};

/// @brief Application-owned persistent CPU worker pool; inject dispatchers instead of creating
/// consumer pools.
///
/// External producers must stop before destruction. Jobs, notifications and terminal observers must
/// not wait or shut down the pool. Shutdown drains accepted contexts and allows their attached
/// children.
class job_system;

/// @brief Independent-job completion with weak runtime identity for foreign-handle
/// rejection.
/// Copies share result storage and its admission reservation. Waiting does not release capacity;
/// dropping the last result owner and finishing scheduler cleanup does.
class job_handle
{
  public:
    /// @brief Create an empty handle or retain its shared completion and weak runtime
    /// identity.
    job_handle() = default;
    /// @brief Share the retained completion and its admission reservation.
    job_handle(const job_handle&) = default;
    /// @brief Transfer completion ownership without releasing its reservation early.
    job_handle(job_handle&&) noexcept = default;
    /// @brief Replace a handle while keeping old result cleanup charged until destruction.
    job_handle& operator=(job_handle other) noexcept;

    /// @brief Report refusal synchronously before observing an independent result.
    [[nodiscard]] job_result admission() const noexcept
    {
        return completion_ ? job_result::success() : job_result::failure(job_failure{rejection_});
    }

    /// @brief Poll without blocking. Pending callbacks and their cleanup report not_ready.
    [[nodiscard]] job_result outcome() const noexcept;

  private:
    friend class job_system;

    explicit job_handle(job_errc rejection) noexcept : rejection_{rejection}
    {
    } ///< Rejected job.

    job_errc rejection_ = job_errc::invalid_handle;         ///< Empty or rejected initiation.
    std::shared_ptr<detail::independent_state> completion_; ///< Holds the admission charge.
    /// @brief Identity used to reject handles from a different runtime or graph builder.
    std::weak_ptr<const void> owner_;
};

/// @brief Observational pool counts; queued/running/waiting and terminal totals describe different
/// states.
/// Execution counts are read under the scheduler lock. Admission fields are independent atomic
/// observations; they do not form a coherent capacity reservation for the caller.
struct job_statistics
{
    /// @brief Number of persistent workers owned by this pool.
    std::size_t workers;
    /// @brief Work ready for dispatch, excluding currently executing callbacks.
    std::size_t queued;
    /// @brief Callbacks currently executing on CPU workers.
    std::size_t running;
    /// @brief Lifetime count of admitted callbacks/tasks.
    std::size_t submitted;
    /// @brief Lifetime terminal count, including failed, skipped and cancelled tasks.
    std::size_t completed;
    /// @brief Accepted tasks awaiting prerequisites, descendants or cleanup.
    std::size_t waiting;
    /// @brief Lifetime real-failure outcomes, including parents inheriting descendant failures.
    std::size_t failed;
    /// @brief Bodies suppressed by unsuccessful prerequisites.
    std::size_t skipped;
    /// @brief Origin-affine callback dispatch totals indexed by priority class.
    std::array<std::size_t, 3> callbacks_dispatched_by_priority;
    /// @brief Notifications executed by coordinator threads rather than workers.
    std::size_t caller_dispatched;
    /// @brief Lifetime cooperative cancellation outcomes, including joined cancelled children.
    std::size_t cancelled;
    /// @brief Ready task counts indexed by high/normal/background priority.
    std::array<std::size_t, 3> queued_by_priority;
    /// @brief Observed dispatch totals indexed by high/normal/background priority.
    std::array<std::size_t, 3> dispatched_by_priority;
    /// @brief Immutable configured record limit; all admission fields are zero when disabled.
    std::size_t admission_capacity;
    /// @brief Currently reserved preparation, execution, cleanup, result and dependency records.
    /// Includes retained terminal results; it is not an unfinished-task count.
    std::size_t admission_records;
    /// @brief High-water reserved records, never exceeding configured capacity.
    /// Includes successful reservations whose later preparation/validation fails.
    std::size_t admission_peak;
    /// @brief Lifetime requests whose entire record reservation did not fit.
    /// Excludes later validation, allocation and shutdown failures after reservation succeeds.
    std::size_t admission_rejected;
};

/// Jobs must not call wait, wait_idle, shutdown, or destroy a scheduler.
class job_system
{
  public:
    /// @brief Copy independent diagnostic counters; shutdown makes lock/wakeup samples quiescent.
    [[nodiscard]] scheduler_profile_report profile_report() const;
    /// @brief Create the configured persistent pool; invalid worker counts/options are rejected
    /// before use.
    ///
    /// @param worker_count Positive number of persistent CPU workers.
    /// @param sanitizer Optional declared-access checking configuration.
    explicit job_system(std::size_t worker_count, job_sanitizer_options sanitizer = {});
    /// @brief Create the configured persistent pool; invalid worker counts/options are rejected
    /// before use.
    ///
    /// @param options Explicit validated configuration/policy for this instance.
    explicit job_system(job_system_options options);
    /// @brief Drain accepted work and release persistent resources; callers must obey the enclosing
    /// coordinator/lifetime contract.
    ~job_system();
    /// @brief Disable copying to preserve unique worker-pool lifecycle ownership.
    job_system(const job_system&) = delete;
    /// @brief Disable copy construction/assignment to preserve unique lifecycle ownership.
    job_system& operator=(const job_system&) = delete;
    /// @brief Disable moving; lifecycle ownership stays with the constructed instance.
    job_system(job_system&&) = delete;
    /// @brief Disable move construction/assignment to preserve unique lifecycle ownership.
    job_system& operator=(job_system&&) = delete;

    /// @brief Configuration result retained across shutdown. Invalid pools start no workers.
    [[nodiscard]] job_result initialization() const noexcept;

    /// @brief Admit a legacy independent callback and retain its completion result for coordinator
    /// observation.
    ///
    /// @param job Nonempty callback; legacy callbacks may own captures and have no job context.
    /// @return Check admission() before relying on callback execution.
    job_handle submit(job_callback job);
    /// @brief Return a non-owning client of the existing pool without creating worker threads.
    [[nodiscard]] job_dispatcher dispatcher() const;
    /// @brief Reserve, validate and snapshot the entire graph before publishing any work.
    /// @param graph Coordinator-built topology; builder storage is outside the admission budget.
    /// @return Check admission() for shutdown, capacity, moved builder or cycle rejection.
    graph_handle submit_graph(const job_graph& graph);
    /// @brief Join an independent callback including cleanup and observe its bounded result.
    [[nodiscard]] job_result wait_result(const job_handle& job) const;
    /// @brief Wait for every node and return the stable graph cause without rethrowing it.
    [[nodiscard]] job_result wait_result(const graph_handle& graph) const;
    /// @brief Wait for accepted work and observer delivery to drain; concurrent producers may
    /// submit afterward.
    /// Bounded mode also drains dispatch storage cleanup. Retained result/marker owners can
    /// still hold admission records; idle does not guarantee capacity for another submission.
    void wait_idle() const;
    /// @brief Drain accepted work or report wrong_thread without blocking the caller.
    [[nodiscard]] job_result try_wait_idle() const;
    /// @brief Deliver up to the requested number of this coordinator's queued notifications.
    ///
    /// @param limit Maximum caller notifications to execute in this pump operation.
    std::size_t dispatch_callbacks(std::size_t limit = std::numeric_limits<std::size_t>::max());
    /// @brief Return a delivery count or refuse invalid configuration and callback reentry.
    [[nodiscard]] atlas::result<std::size_t, job_failure>
    try_dispatch_callbacks(std::size_t limit = std::numeric_limits<std::size_t>::max());

    /// @brief Stop accepting new roots, drain accepted work and join owned workers; never call from
    /// a job.
    /// Accepted contexts can still submit children subject to the shared admission limit.
    /// Retained handles remain valid and can keep their reservations after shutdown returns.
    void shutdown();
    /// @brief Stop and join from a coordinator, or report wrong_thread before closing admission.
    [[nodiscard]] job_result try_shutdown();
    /// @brief Return an observational snapshot of this instance's counters without resetting them.
    [[nodiscard]] job_statistics statistics() const;
    /// @brief Copy bounded declared-access diagnostics, including dropped-report counts.
    [[nodiscard]] job_sanitizer_report sanitizer_report() const;
    /// @brief Copy the bounded incremental-task trace; pending or dropped entries indicate an
    /// incomplete capture.
    [[nodiscard]] job_trace_report trace_report() const;

  private:
    /// @brief Owned private implementation storage; destruction follows the enclosing lifecycle
    /// contract.
    std::shared_ptr<detail::scheduler> impl_;
};
} // namespace atlas::jobs
