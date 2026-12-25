/**
 * @file
 * @brief Protected shared scheduler queues, worker state and lifecycle accounting.
 */

#pragma once

#include "access_registry.hpp"
#include "admission_budget.hpp"
#include "priority_queue.hpp"
#include "scheduler_profile.hpp"
#include "task_state.hpp"
#include <atlas/jobs/job_system.hpp>

#include <condition_variable>
#include <thread>
#include <vector>

namespace atlas::jobs::detail
{
/// @brief Protected worker-pool state shared by direct dispatch, legacy graphs and notification
/// delivery.
struct scheduler : std::enable_shared_from_this<scheduler>
{
    /// @brief A rejected configuration starts no workers and permanently refuses admission.
    const std::optional<job_errc> initialization_error;
    /// @brief Shared record budget retained by accepted work and its results.
    const std::shared_ptr<admission_budget> admission;
    /// @brief Fixed diagnostic storage allocated only for explicitly profiled runtimes.
    const std::unique_ptr<scheduler_profile> profile;
    /// @brief Process-local identity assigned once, without adding per-task identity atomics.
    const std::uint64_t runtime_id;
    /// @brief Signal the worker condition and count the call when scheduler profiling is enabled.
    /// @pre The calling thread owns mutex.
    void notify_available(bool all = true);
    /// @brief Issue min(count, parked_workers) worker notify_one calls.
    /// @param count Newly published shared-ready entries in this publication group.
    /// @pre The calling thread owns mutex.
    void notify_ready(std::size_t count);
    /// @brief Broadcast only when the pool idle predicate can satisfy registered drain waits.
    /// @pre The calling thread owns mutex.
    void notify_progress();
    /// @brief Signal the origin's registered task or drain wait after affine publication.
    void notify_mailbox(callback_mailbox& mailbox);
    /// @brief Wake each registered coordinator observing this task's terminal result.
    void notify_task(task_state& task);
    /// @brief Initialize protected worker-pool state shared by direct dispatch, legacy graphs and
    /// notification delivery.
    explicit scheduler(job_system_options options);
    /// @brief Record execution-thread identity and callback start timing before running a body.
    void start_task(task_state& task, std::size_t worker_index, bool caller = false);
    /// @brief Look up or create the calling thread's notification mailbox for this runtime.
    std::shared_ptr<callback_mailbox> current_mailbox(bool create);
    /// @brief Close a caller mailbox and queue abandoned deliveries for cleanup without invocation.
    void close_mailbox(const std::shared_ptr<callback_mailbox>& mailbox);
    /// @brief Take and execute one eligible caller-affine notification outside the scheduler lock.
    bool dispatch_one(const std::shared_ptr<callback_mailbox>& mailbox);
    /// @brief Deliver up to the requested number of this coordinator's queued notifications.
    std::size_t dispatch_callbacks(std::size_t limit);
    /// @brief Cooperatively pump the caller's mailbox until the requested task becomes terminal.
    void wait_for(const std::shared_ptr<task_state>& task);
    /// @brief Pump caller notifications while waiting for queues, running work and observers to
    /// drain.
    void wait_for_idle();
    /// @brief Check the pool's idle predicate while its scheduler state is protected.
    bool is_idle() const;
    /// @brief Select weighted ready work, preserving affine notifications and fixed-worker
    /// ownership.
    [[nodiscard]] bool take_work(ready_queue& work, std::size_t worker_index);
    /// @brief Link prepared work and signal affine delivery; the caller signals shared-ready work.
    /// @pre The calling thread owns mutex.
    void enqueue_task(const std::shared_ptr<task_state>& task);
    /// @brief Run one persistent worker's dispatch loop, parking only while no eligible work is
    /// available.
    void run(const std::stop_token& stop, ready_queue& work, std::size_t worker_index);
    /// @brief Publish legacy callback completion and retire user-owned error state outside
    /// scheduler locks.
    void finish_legacy(ready_queue& retired, const std::optional<job_failure>& outcome);
    /// @brief Serialize shutdown, drain accepted work and signal/join persistent workers.
    void drain_and_stop();
    /// @brief Distinguish saturation from permanent closure after a failed reservation.
    job_errc capacity_refusal(bool attached);
    /// @brief Prepare a direct task and publish its prerequisite links as one admission operation.
    task_handle submit_task(job_label label, task_body body,
                            std::span<const task_handle> prerequisites,
                            const std::shared_ptr<task_state>& parent, job_options options,
                            std::shared_ptr<callback_mailbox> target = {});
    /// @brief Publish bounded groups of ready children, committing a prepared prefix before
    /// failure.
    [[nodiscard]] job_result submit_ready_batch(std::size_t size,
                                                const std::function<ready_task()>& next,
                                                const std::shared_ptr<task_state>& parent);
    /// @brief Mark and enqueue eligible work; the caller groups shared-ready notification counts.
    /// @pre The calling thread owns mutex.
    void queue_task(const std::shared_ptr<task_state>& task);
    /// @brief Validate direct-task inputs and allocate publication storage before taking the commit
    /// lock.
    [[nodiscard]] job_result prepare_task(task_submission& prepared, job_label label,
                                          task_body body,
                                          std::span<const task_handle> prerequisites,
                                          job_options options, admission_lease reservation);
    /// @brief Commit a prepared task and its dependencies while preserving parent join accounting.
    void publish_task(task_submission& prepared, const std::shared_ptr<task_state>& parent);
    /// @brief Reserve bounded task-trace metadata when incremental capture is enabled.
    void prepare_trace(task_submission& prepared, const std::shared_ptr<task_state>& parent);
    /// @brief Commit terminal timing/outcome metadata into the task's admitted trace slot.
    void finish_trace(task_state& task, job_status status, task_clock::time_point now);
    /// @brief Execute a task body and preserve its original failure while retiring access guards.
    job_cause invoke_task(const std::shared_ptr<task_state>& task);
    /// @brief Run ready work, apply cancellation/failure policy and release its body contribution
    /// to the join.
    void execute_task(const std::shared_ptr<task_state>& task);
    /// @brief Finish task/ancestor joins and perform user cleanup and observation outside scheduler
    /// locks.
    void complete_task(std::shared_ptr<task_state> task);
    /// @brief Deliver immutable terminal metadata outside the pool lock and retire observer-drain
    /// accounting.
    void observe_task(const std::shared_ptr<task_state>& task, std::uint64_t parent_id);
    /// @brief Publish a task's immutable terminal result and release eligible dependents under the
    /// pool lock.
    std::shared_ptr<task_state> finalize_task(const std::shared_ptr<task_state>& task);
    /// @brief Release successor prerequisite counts and retain deterministic failure selection.
    void publish_successors(const std::shared_ptr<task_state>& task);
    /// @brief Merge prerequisite failure/cancellation without replacing an earlier stable real
    /// failure.
    static void inherit_failure(task_state& destination, const std::shared_ptr<task_state>& source,
                                std::size_t order, retired_failure& retired);

    /// @brief Configured persistent worker count; must be positive.
    const std::size_t worker_count;
    /// @brief Validated per-task monotonic storage policy shared by this pool.
    const scratch_options scratch_config;
    /// @brief Maximum admitted direct-task records; zero disables bounded tracing.
    const std::size_t trace_capacity;
    /// @brief Optional shared terminal observer retained while the runtime drains deliveries.
    const std::shared_ptr<job_observer> observer;
    /// @brief Original OS thread IDs indexed by worker slot when observation is enabled.
    std::vector<std::thread::id> execution_threads;
    /// @brief Terminal observer deliveries still contributing to idle/shutdown draining.
    std::size_t observing{0};
    /// @brief Bounded-mode dispatches retaining worker/caller storage through cleanup.
    std::size_t retiring{0};
    /// @brief Steady-clock origin used to convert captured event timestamps.
    const task_clock::time_point epoch{task_clock::now()};
    /// @brief Bounded owning direct-task records admitted for this capture.
    std::vector<task_trace> trace_records;
    /// @brief Number of direct tasks admitted into bounded trace storage during this runtime.
    std::size_t trace_admitted{0};
    /// @brief Direct tasks not admitted after trace record capacity was exhausted.
    std::size_t trace_dropped{0};
    /// @brief Next runtime-local direct-task identity assigned at admission.
    std::uint64_t next_task_id{1};
    /// @brief Declared-access checker configuration/state; disabled checking does not remove basic
    /// contracts.
    std::shared_ptr<access_registry> sanitizer;
    /// @brief Stable owner token used for builder/runtime identity checks.
    std::shared_ptr<const void> identity{std::make_shared<const int>(0)};
    /// @brief Protects scheduler queues, task transitions and native trace storage.
    mutable scheduler_mutex mutex;
    /// @brief Mutex serializing worker-pool shutdown callers.
    std::mutex lifecycle_mutex;
    /// @brief Condition variable waking persistent workers when work or shutdown becomes available.
    std::condition_variable_any available;
    /// @brief Separate coordinator completion/drain/caller-mailbox wait domain.
    std::condition_variable_any progress;
    /// @brief Workers inside available.wait, including those awaiting mutex reacquisition.
    /// Protected by mutex; this is not an OS parking count.
    std::size_t parked_workers{0};
    /// @brief Coordinators registered in task/drain waits, including mutex reacquisition.
    /// Protected by mutex; each registration also identifies its task or idle/mailbox predicate.
    std::size_t progress_waiters{0};
    /// @brief Registered pool-drain waiters, a subset of progress_waiters.
    std::size_t idle_waiters{0};
    /// @brief Shared ready work grouped by weighted dispatch priority.
    priority_queue queue;
    /// @brief Per-worker affine queues preserving notification origin ownership.
    std::vector<std::shared_ptr<callback_mailbox>> worker_mailboxes;
    /// @brief Ready affine-notification counts indexed by priority class.
    std::array<std::size_t, 3> affine_queued{};
    /// @brief Notifications executed by coordinator threads rather than workers.
    std::size_t caller_dispatched{0};
    /// @brief Number of origin-affine notifications dispatched by this execution state.
    std::array<std::size_t, 3> callbacks_dispatched{};
    /// @brief Per-worker turn selection between affine notifications and shared ready work.
    std::vector<unsigned char> callback_turn;
    /// @brief Per-worker reusable ready-entry lists used for dispatch without allocating queue
    /// nodes.
    std::vector<ready_queue> worker_scratch;
    /// @brief Callbacks currently executing on CPU workers.
    std::size_t running{0};
    /// @brief Total accepted direct tasks and legacy callbacks.
    std::size_t submitted{0};
    /// @brief Total completed callbacks/tasks, including suppressed and failed outcomes.
    std::size_t completed{0};
    /// @brief Accepted tasks awaiting dependencies, descendants or scoped cleanup.
    std::size_t waiting{0};
    /// @brief Failed terminal outcomes, including parents inheriting descendant failures.
    std::size_t failed{0};
    /// @brief Total callbacks/tasks suppressed by inherited failure.
    std::size_t skipped{0};
    /// @brief Cooperative cancellation outcomes, including joined descendants.
    std::size_t cancelled{0};
    /// @brief Whether new root jobs and graphs may be admitted.
    bool accepting{true};
    /// Workers stop/join before shared scheduling state is destroyed.
    std::vector<std::jthread> workers;
};
} // namespace atlas::jobs::detail
