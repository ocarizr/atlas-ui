/**
 * @file
 * @brief Direct root/child/continuation dispatch and executor-created context contracts.
 */

#include <atlas/jobs/job_dispatcher.hpp>

#include "execution_context.hpp"
#include "scheduler_state.hpp"

namespace atlas::jobs
{
/// @brief Bind a non-owning client to an existing shared pool.
job_dispatcher::job_dispatcher(std::weak_ptr<detail::scheduler> scheduler)
    : scheduler_{std::move(scheduler)}
{
}

/// @brief Return the origin-thread registration interface for completion notifications.
completion_callbacks job_dispatcher::callbacks() const
{
    return completion_callbacks{scheduler_, options_.priority};
}

/// @brief Return the origin-thread registration interface for completion notifications.
completion_callbacks job_context::callbacks() const
{
    return completion_callbacks{scheduler_, active_task()->options.priority};
}

/// @brief Create a non-owning dispatch view with explicit priority and cooperative cancellation
/// policy.
job_dispatcher job_dispatcher::with_options(job_options options) const
{
    if (options.priority != job_priority::high && options.priority != job_priority::normal &&
        options.priority != job_priority::background)
    {
        throw std::invalid_argument{"Invalid job priority"};
    }

    auto result = *this;
    result.options_ = std::move(options);
    return result;
}

/// @brief Inspect this scope's cooperative cancellation token without cancelling running code
/// forcibly.
bool job_context::stop_requested() const
{
    return checked_task().options.cancellation.stop_requested();
}

/// @brief Throw the cancellation cause when requested; prior writes are not rolled back.
void job_context::throw_if_cancelled() const
{
    if (stop_requested())
    {
        throw job_cancelled{};
    }
}

/// @brief Read this task's effective scheduling class; categories do not set priority.
job_priority job_context::priority() const
{
    return checked_task().options.priority;
}

/// @brief Validate the shared runtime and admit a root or explicit parent-linked task with this
/// client's policy.
task_handle job_dispatcher::submit(job_label label, detail::task_body body,
                                   std::span<const task_handle> prerequisites,
                                   const std::shared_ptr<detail::task_state>& parent) const
{
    if (!body)
    {
        return task_handle{job_errc::invalid_callback};
    }

    auto scheduler = scheduler_.lock();
    if (!scheduler)
    {
        throw std::logic_error{"The job runtime is no longer available"};
    }

    return scheduler->submit_task(std::move(label), std::move(body), prerequisites, parent,
                                  parent ? parent->options : options_);
}

/// @brief Create a named fan-in task that completes after its prerequisites succeed.
task_handle job_dispatcher::fence(job_label label, std::span<const task_handle> prerequisites) const
{
    return submit(
        std::move(label),
        [](job_context&)
        {
            return job_result::success();
        },
        prerequisites);
}

/// @brief Create a named fan-in task that completes after its prerequisites succeed.
task_handle job_dispatcher::fence(job_label label,
                                  std::initializer_list<task_handle> prerequisites) const
{
    return fence(std::move(label), std::span{prerequisites.begin(), prerequisites.size()});
}

/// @brief Bind an executor-created context to its runtime and currently executing parent scope.
job_context::job_context(std::weak_ptr<detail::scheduler> scheduler,
                         std::weak_ptr<detail::task_state> parent)
    : scheduler_{std::move(scheduler)}, parent_{std::move(parent)}
{
}

/// @brief Admit an attached child with optional prerequisites while the current parent body is
/// executing.
task_handle job_context::submit(job_label label, detail::task_body body,
                                std::span<const task_handle> prerequisites) const
{
    auto parent = active_task();
    return job_dispatcher{scheduler_}.submit(std::move(label), std::move(body), prerequisites,
                                             parent);
}

/// @brief Validate that this executor-created context is used by its still-executing callback.
std::shared_ptr<detail::task_state> job_context::active_task() const
{
    (void)checked_task();
    return parent_.lock();
}

/// @brief The executor owns the live task; immutable weak-owner identity rejects stale/foreign
/// contexts without creating temporary shared owners on each capability check.
detail::task_state& job_context::checked_task() const
{
    auto* task = detail::current_task;
    if (!task || parent_.owner_before(task->marker->task) ||
        task->marker->task.owner_before(parent_))
    {
        throw std::logic_error{"A job context is usable only inside its originating callback"};
    }

    return *task;
}

/// @brief Return an independent default-policy client of the same pool; it does not attach new
/// roots to this scope.
job_dispatcher job_context::dispatcher() const
{
    (void)checked_task();
    return job_dispatcher{scheduler_};
}

/// @brief Borrow the task-owned monotonic resource until scoped descendants and input cleanup
/// finish.
std::pmr::memory_resource& job_context::scratch() const
{
    auto& task = checked_task();
    const auto& scheduler = *detail::current_scheduler;

    if (!task.scratch)
    {
        task.scratch = std::make_unique<detail::scratch_resource>(scheduler.scratch_config);
    }

    return *task.scratch;
}

/// @brief Submit a separate continuation gated on the active scope's terminal publication.
task_handle job_context::continue_task(job_label label, detail::task_body body) const
{
    const task_handle prerequisite{active_task()};
    return job_dispatcher{scheduler_}
        .with_options(prerequisite.state_->options)
        .submit(std::move(label), std::move(body), std::span{&prerequisite, 1});
}

/// @brief Register declared memory regions atomically and retain the returned guard through the
/// actual accesses.
access_guard job_context::access(std::span<const memory_access> regions) const
{
    const auto& task = checked_task();
    const auto& registry = detail::current_scheduler->sanitizer;
    const auto token = registry->acquire(task, regions);
    if (token == 0)
    {
        return {};
    }

    return access_guard{registry, token};
}

/// @brief Register declared memory regions atomically and retain the returned guard through the
/// actual accesses.
access_guard job_context::access(std::initializer_list<memory_access> regions) const
{
    return access(std::span{regions.begin(), regions.size()});
}

/// @brief Register declared memory regions atomically and retain the returned guard through the
/// actual accesses.
access_guard job_context::access(memory_access region) const
{
    return access(std::span{&region, 1});
}
} // namespace atlas::jobs
