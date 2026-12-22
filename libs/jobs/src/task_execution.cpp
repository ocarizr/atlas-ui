/**
 * @file
 * @brief Worker-side invocation, cooperative cancellation and scoped cleanup.
 */

#include "execution_context.hpp"
#include "scheduler_state.hpp"

namespace atlas::jobs::detail
{
namespace
{
/// @brief Install callback capabilities only for the lifetime of the active invocation.
struct callback_scope
{
    scheduler* previous_scheduler; ///< A worker may already be bound to this runtime.
    task_state* previous_task;     ///< Coordinators must lose callback privileges on every exit.

    /// @brief Save the thread's previous task and scheduler before installing this invocation.
    callback_scope(scheduler* runtime, task_state* task) noexcept
        : previous_scheduler{std::exchange(current_scheduler, runtime)},
          previous_task{std::exchange(current_task, task)}
    {
    }

    callback_scope(const callback_scope&) = delete; ///< Unique restoration responsibility.
    callback_scope& operator=(const callback_scope&) = delete; ///< Never rebind an active scope.

    /// @brief Restore the outer context before handling failures or retiring access guards.
    ~callback_scope()
    {
        current_task = previous_task;
        current_scheduler = previous_scheduler;
    }
};
} // namespace

/// @brief Execute a task body and preserve its original failure while retiring access guards.
job_cause scheduler::invoke_task(const std::shared_ptr<task_state>& task)
{
    if (task->delivery_abandoned())
    {
        return {task->notification->delivery_error,
                job_failure{job_errc::delivery_failed, 0, task->id}};
    }

    if (task->skipped)
    {
        return {};
    }

    if (task->body_suppressed)
    {
        return {task->cancellation_error, job_failure{job_errc::cancelled, 0, task->id}};
    }

    job_context context{weak_from_this(), task};
    job_cause cause;
    auto& error = cause.error;
    auto& failure = cause.failure;
    try
    {
        const callback_scope scope{this, task.get()};
        const auto result = task->body(context);
        if (const auto* returned = result.error_if())
        {
            failure = *returned;
            failure->origin = task->id;
        }
    }
    catch (const job_cancelled&)
    {
        failure = job_failure{job_errc::cancelled, 0, task->id};
        error = std::current_exception();
    }
    catch (...)
    {
        failure = job_failure{job_errc::legacy_exception, 0, task->id};
        error = std::current_exception();
    }

#if ATLAS_JOBS_SANITIZER
    try
    {
        if (sanitizer->finish(*task))
        {
            // An ownership violation must not disappear behind cancellation.
            if (!failure || failure->code == job_errc::cancelled)
            {
                failure = job_failure{job_errc::ownership_violation, 0, task->id};
                error = std::make_exception_ptr(
                    job_sanitizer_error{"A declared access guard escaped its job callback"});
            }
        }
    }
    catch (...)
    {
        if (!failure || failure->code == job_errc::cancelled)
        {
            failure = job_failure{job_errc::ownership_violation, 0, task->id};
            error = std::current_exception();
        }
    }

#endif
    return cause;
}

/// @brief Run ready work, apply cancellation/failure policy and release its body contribution to
/// the join.
void scheduler::execute_task(const std::shared_ptr<task_state>& task)
{
    task->outcome = invoke_task(task);
    bool finish = false;
    {
        const std::lock_guard lock{mutex};
        task->body_open = false;
        task->body_finished = task_clock::now();
        task->status.store(job_status::joining);
        --running;
        ++waiting;
        finish = --task->unfinished == 0;
    }
    if (finish)
    {
        complete_task(task);
    }
}
} // namespace atlas::jobs::detail
