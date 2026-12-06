/**
 * @file
 * @brief Direct-task ownership, prerequisite links and scoped join metadata.
 */

#pragma once

#include "graph_state.hpp"
#include "scratch_resource.hpp"
#include "thread_identity.hpp"
#include <atlas/jobs/job_dispatcher.hpp>

#include <atomic>
#include <chrono>
#include <limits>
#include <optional>
#include <thread>

namespace atlas::jobs::detail
{
/// @brief Origin-thread notification queue with explicit owner-exit and affine delivery state.
struct callback_mailbox;

/// @brief Delivery-only storage created before admitting an origin-affine notification task.
struct notification_state
{
    std::shared_ptr<callback_mailbox>
        target; ///< Retain the delivery mailbox through task teardown.
    std::exception_ptr
        delivery_error; ///< Prepared owner-exit error; released outside scheduler locks.
    std::thread::id origin{std::this_thread::get_id()}; ///< Diagnostic OS identity, not ownership.
    bool abandoned{false};                              ///< Origin exited before delivery.
    bool caller_thread{false}; ///< Dispatched by a caller rather than a pool worker.
};

/// @brief Steady clock used by direct-task submission/execution timing.
using task_clock = std::chrono::steady_clock;

/// @brief Retained failure ownership that can be destroyed outside scheduler critical sections.
struct retired_failure
{
    /// @brief Retained original task carrying a propagated user failure.
    std::shared_ptr<task_state> source;
    /// @brief Original node/operation exception retained for coordinator observation.
    std::exception_ptr error;
};

/// @brief Prepared prerequisite-to-successor edge with stable failure ordering and retired error
/// storage.
struct dependency_link
{
    /// @brief Retained dependent task made eligible when its prerequisite count reaches zero.
    std::shared_ptr<task_state> successor;
    /// @brief Stable registration sequence used when choosing an inherited failure.
    std::size_t order;
    /// @brief Detached work/error ownership destroyed after releasing scheduler locks.
    retired_failure retired;
};

/// Cycle metadata must not revive completed task states under the pool mutex:
/// their stored exception objects may have user-defined cleanup.
struct task_marker
{
    /// @brief Charge cycle metadata retained by unfinished parent/dependent scopes.
    std::shared_ptr<void> admission;
    /// @brief Weak task reference for cycle traversal without retaining user-owned state.
    std::weak_ptr<task_state> task;
    /// @brief Whether the marked task has published its terminal result.
    bool terminal{false};
};

/// @brief Retained direct-task result and join/dependency state; terminal status publishes
/// immutable outcomes.
struct task_state
{
    /// @brief Release capacity after all task members and retained results are destroyed.
    std::shared_ptr<void> admission;
    /// @brief Weak runtime reference used by retained task handles.
    std::weak_ptr<scheduler> runtime;
    /// @brief Immutable origin token permits late registration without retaining a thread object.
    std::uint64_t creator_thread{0};
    /// @brief Immutable submitting scope ID, or zero for independent roots; IDs never repeat per
    /// runtime.
    std::uint64_t creator{0};
    /// @brief Null for ordinary tasks, including sources to which callbacks are later attached.
    std::unique_ptr<notification_state> notification;

    /// @brief Ordinary tasks cannot have abandoned affine delivery.
    bool delivery_abandoned() const noexcept
    {
        return notification && notification->abandoned;
    }

    /// @brief Only notification tasks can execute on an origin coordinator.
    bool caller_thread() const noexcept
    {
        return notification && notification->caller_thread;
    }

    /// @brief Owned diagnostic task name retained through observation.
    std::string name;
    /// @brief Owned diagnostic category; categories do not select priority.
    std::string category;
    /// @brief Runtime-local task identity used for diagnostic correlation.
    std::uint64_t id{0};
    /// @brief Monotonic runtime-local dispatch order for observational scheduling diagnostics.
    std::uint64_t dispatch_index{0};
    /// @brief Dispatch priority and cooperative cancellation policy.
    job_options options;
    /// @brief Prepared cancellation cause retained without constructing it during terminal
    /// publication.
    std::exception_ptr cancellation_error;
    /// @brief Whether this task's own body was suppressed or cooperatively cancelled.
    bool own_cancelled{false};
    /// @brief Whether cancellation prevented invocation of the task's body.
    bool body_suppressed{false};
    /// @brief Whether a prerequisite/descendant contributed cancellation to this outcome.
    bool inherited_cancelled{false};
    /// @brief Whether final stable outcome selection chose cancellation rather than a real failure.
    bool outcome_cancelled{false};
    /// @brief Original worker slot used for execution attribution.
    std::size_t worker_index{0};
    /// @brief Lazily allocated task-owned temporary resource.
    std::unique_ptr<scratch_resource> scratch;
    /// @brief Terminal scratch high-water/call statistics retained after storage reclamation.
    scratch_statistics scratch_usage;
    /// @brief Optional native record allocated only when tracing is enabled.
    std::unique_ptr<task_trace> trace;
    /// @brief Runtime identity used for foreign-handle validation without owning the runtime.
    std::weak_ptr<const void> owner;
    /// @brief Retained executable work/input; user cleanup is retired outside scheduler locks.
    task_body body;
    /// @brief Current execution status; terminal publication makes the result immutable.
    std::atomic<job_status> status{job_status::pending};
    /// @brief Prepared ready-queue linkage, reused during publication rather than allocated under
    /// locks.
    ready_queue entry;
    /// @brief Prepared successor edges or completion registrations awaiting this task's terminal
    /// result.
    std::list<dependency_link> subscribers;
    /// @brief Shared cycle marker that may outlive terminal task storage.
    std::shared_ptr<task_marker> marker{std::make_shared<task_marker>()};
    /// @brief Dependency markers used to reject direct/implicit join cycles.
    std::list<std::shared_ptr<task_marker>> waits_for;
    /// @brief Retained parent scope whose descendant join includes this task.
    std::shared_ptr<task_state> parent;
    /// @brief Stable child-registration order used to select deterministic failure causes.
    std::size_t child_order{0};
    /// @brief Next child-registration sequence assigned within this scope.
    std::size_t next_child{0};
    /// @brief Outstanding body/descendant contributions to scoped completion.
    std::size_t unfinished{1};
    /// @brief Unfinished prerequisites; only the transition to zero makes work eligible.
    std::size_t remaining{0};
    /// @brief Earliest registered real failure retained for stable outcome selection.
    std::size_t error_order{std::numeric_limits<std::size_t>::max()};
    /// @brief Whether the originating callback may still use its injected context.
    bool body_open{false};
    /// @brief Whether inherited failure suppressed this body at ready publication.
    bool skipped{false};
    /// @brief A pending coordinator wait was registered; sticky until terminal publication.
    /// Protected by scheduler mutex and grouped with the other lifecycle flags.
    bool completion_wait_requested{false};
    /// @brief Original exception thrown by this task's callback.
    std::exception_ptr own_error;
    /// @brief Stable failure inherited from prerequisites or descendants.
    std::exception_ptr inherited_error;
    /// @brief Original exception selected for the published terminal outcome.
    std::exception_ptr outcome;
    /// @brief Retained source of the stable propagated failure.
    std::shared_ptr<task_state> failure_source;
    /// @brief Deferred parent failure ownership destroyed outside the scheduler lock.
    retired_failure retired_parent;
    /// @brief Time of successful scheduler admission.
    task_clock::time_point submitted;
    /// @brief Time when all prerequisites allowed ready publication.
    task_clock::time_point queued;
    /// @brief Time of dispatch, including suppressed-body dispatch.
    task_clock::time_point started;
    /// @brief Timestamp when the callback body returned, before descendant joins finish.
    task_clock::time_point body_finished;
    /// @brief Terminal direct-task durations separated by execution phase.
    task_timing timing{};
};

/// @brief Recognize success, failure, skipped and cancelled outcomes as completed states.
inline bool terminal(job_status status)
{
    return status == job_status::succeeded || status == job_status::failed ||
           status == job_status::skipped || status == job_status::cancelled;
}

/// Prepared storage survives the publication lock, including retired user errors.
struct task_submission
{
    /// @brief Initialize prepared admission storage retained across publication so user cleanup
    /// stays outside pool locks.
    task_submission() = default;
    /// @brief Disable copy construction/assignment to preserve unique lifecycle ownership.
    task_submission(const task_submission&) = delete;
    /// @brief Disable copy construction/assignment to preserve unique lifecycle ownership.
    task_submission& operator=(const task_submission&) = delete;
    /// @brief Prepared task retained across publication and post-lock cleanup.
    std::shared_ptr<task_state> task;
    /// @brief Validated prerequisite states retained through publication.
    std::vector<std::shared_ptr<task_state>> dependencies;
    /// @brief Inline retained predecessor for the common one-dependency path.
    std::shared_ptr<task_state> single_dependency;

    /// @brief Borrow validated owners in stable registration order without allocating for one edge.
    std::span<const std::shared_ptr<task_state>> prerequisites() const noexcept
    {
        return single_dependency ? std::span{&single_dependency, 1} : std::span{dependencies};
    }

    /// @brief Prepared successor edges for allocation-safe admission.
    std::optional<std::list<dependency_link>> links;
    /// @brief Detached dependency edges whose user-owned state is destroyed after unlocking.
    std::optional<std::list<dependency_link>> retired_links;
    /// @brief Prepared weak cycle edge from the joining parent to this child.
    std::optional<std::list<std::shared_ptr<task_marker>>> parent_edge;
};
} // namespace atlas::jobs::detail
