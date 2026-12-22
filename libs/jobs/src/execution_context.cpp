/**
 * @file
 * @brief Thread-local executor identity and restrictions on blocking/reentrant operations.
 */

#include "execution_context.hpp"
#include <atlas/jobs/execution.hpp>

#include <stdexcept>

namespace atlas::jobs::detail
{
/// @brief Pool currently executing on this thread, used to validate context ownership.
thread_local scheduler* current_scheduler = nullptr;
/// @brief Current worker slot while executing worker-owned work; ignored outside that context.
thread_local std::size_t current_worker_index = 0;
/// @brief Whether this thread belongs to the persistent CPU pool and must not perform worker waits.
thread_local bool worker_thread = false;
/// @brief Whether terminal observation is running, including on a coordinator that must not wait.
thread_local bool observing_job = false;
/// @brief Currently executing callback scope; saved contexts cannot substitute another scope.
thread_local task_state* current_task = nullptr;

/// @brief Reject blocking lifecycle operations from workers, executing callbacks and terminal
/// observers.
void require_coordinator()
{
    if (!is_coordinator_thread())
    {
        throw std::logic_error{
            "Job and completion callbacks must not wait, pump callbacks, or shut down the runtime"};
    }
}
} // namespace atlas::jobs::detail

namespace atlas::jobs
{
/// @brief Restrict callback execution even when invoked inline on an otherwise idle coordinator.
nonblocking_scope::nonblocking_scope() noexcept : previous_{detail::observing_job}
{
    detail::observing_job = true;
}

/// @brief Restore the previous observer context.
nonblocking_scope::~nonblocking_scope()
{
    detail::observing_job = previous_;
}

/// @brief Share the wait precondition with adapters that report typed refusals.
bool is_coordinator_thread() noexcept
{
    return !detail::worker_thread && !detail::current_task && !detail::observing_job;
}

/// @brief Reuse the wait restriction as an admission precondition for joined adapters.
void require_coordinator_thread()
{
    detail::require_coordinator();
}
} // namespace atlas::jobs
