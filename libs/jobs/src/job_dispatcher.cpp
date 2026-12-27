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
    const auto* task = current();
    return task ? completion_callbacks{scheduler_, task->options.priority}
                : completion_callbacks{{}, job_priority::normal};
}

/// @brief Create a non-owning dispatch view with explicit priority and cooperative cancellation
/// policy.
job_dispatcher job_dispatcher::with_options(job_options options) const
{
    auto result = *this;
    result.options_ = std::move(options);
    return result;
}

/// @brief A rejected priority leaves the existing dispatch policy unchanged.
std::optional<job_dispatcher> job_dispatcher::try_with_options(job_options options) const noexcept
{
    if (options.priority > job_priority::background)
    {
        return std::nullopt;
    }

    return with_options(std::move(options));
}

/// @brief Inspect this scope's cooperative cancellation token without cancelling running code
/// forcibly.
bool job_context::stop_requested() const
{
    const auto* task = current();
    return !task || task->options.cancellation.stop_requested();
}

/// @brief A retained context cannot observe the policy of a later callback.
job_result job_context::cancellation() const noexcept
{
    const auto* task = current();
    if (!task)
    {
        return job_result::failure(job_failure{job_errc::wrong_thread});
    }

    return task->options.cancellation.stop_requested()
               ? job_result::failure(job_failure{job_errc::cancelled})
               : job_result::success();
}

/// @brief Read this task's effective scheduling class; categories do not set priority.
std::optional<job_priority> job_context::priority() const noexcept
{
    if (const auto* task = current())
    {
        return task->options.priority;
    }

    return std::nullopt;
}

/// @brief Check task preconditions before charging the shared admission budget.
task_handle job_dispatcher::submit_checked(job_label label, detail::task_body body,
                                           std::span<const task_handle> prerequisites,
                                           const std::shared_ptr<detail::task_state>& parent) const
{
    if (options_.priority > job_priority::background)
    {
        return task_handle{job_errc::invalid_priority};
    }

    if (label.name.empty() || !body)
    {
        return task_handle{label.name.empty() ? job_errc::invalid_name
                                              : job_errc::invalid_callback};
    }

    auto scheduler = scheduler_.lock();
    if (!scheduler)
    {
        return task_handle{job_errc::stopped};
    }

    return scheduler->submit_task(std::move(label), std::move(body), prerequisites, parent,
                                  parent ? parent->options : options_);
}

/// @brief Use a no-op body to join the whole dependency set through one completion marker.
task_handle job_dispatcher::try_fence(job_label label,
                                      std::span<const task_handle> prerequisites) const
{
    return submit_checked(
        std::move(label),
        [](job_context&)
        {
            return job_result::success();
        },
        prerequisites);
}

/// @brief Only an executor-owned live callback can extend its current scope.
task_handle job_context::submit_child(job_label label, detail::task_body body,
                                      std::span<const task_handle> prerequisites) const
{
    auto parent = parent_.lock();
    if (!parent || parent.get() != detail::current_task)
    {
        return task_handle{job_errc::wrong_thread};
    }

    return job_dispatcher{scheduler_}.submit_checked(std::move(label), std::move(body),
                                                     prerequisites, parent);
}

/// @brief Validate the shared runtime and admit a root or explicit parent-linked task with this
/// client's policy.
task_handle job_dispatcher::submit(job_label label, detail::task_body body,
                                   std::span<const task_handle> prerequisites,
                                   const std::shared_ptr<detail::task_state>& parent) const
{
    return submit_checked(std::move(label), std::move(body), prerequisites, parent);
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
    return submit_child(std::move(label), std::move(body), prerequisites);
}

/// @brief Validate that this executor-created context is used by its still-executing callback.
std::shared_ptr<detail::task_state> job_context::active_task() const
{
    return current() ? parent_.lock() : nullptr;
}

/// @brief The executor owns the live task; immutable weak-owner identity rejects stale/foreign
/// contexts without creating temporary shared owners on each capability check.
detail::task_state* job_context::current() const noexcept
{
    auto* task = detail::current_task;
    if (!task || parent_.owner_before(task->marker->task) ||
        task->marker->task.owner_before(parent_))
    {
        return nullptr;
    }

    return task;
}

/// @brief Return an independent default-policy client of the same pool; it does not attach new
/// roots to this scope.
std::optional<job_dispatcher> job_context::dispatcher() const
{
    if (!current())
    {
        return std::nullopt;
    }

    return job_dispatcher{scheduler_};
}

/// @brief Reject escaped contexts before allocating any scratch resource.
scratch_allocator* job_context::try_scratch() const
{
    auto* task = current();
    if (!task)
    {
        return nullptr;
    }

    if (!task->scratch)
    {
        task->scratch.reset(
            new (std::nothrow) detail::scratch_resource(detail::current_scheduler->scratch_config));
    }

    return task->scratch.get();
}

/// @brief Submit a separate continuation gated on the active scope's terminal publication.
task_handle job_context::continue_task(job_label label, detail::task_body body) const
{
    if (!current())
    {
        return task_handle{job_errc::wrong_thread};
    }

    const task_handle prerequisite{parent_.lock()};
    return job_dispatcher{scheduler_}
        .with_options(prerequisite.state_->options)
        .submit_checked(std::move(label), std::move(body), std::span{&prerequisite, 1});
}

/// @brief Refuse invalid or conflicting declarations before admitting a borrowed region.
atlas::result<access_guard, job_failure>
job_context::try_access(std::span<const memory_access> regions) const
{
    /// @brief Transfer the live guard or return a typed declaration refusal.
    using access_result = atlas::result<access_guard, job_failure>;
    auto* task = current();
    if (!task)
    {
        return access_result::failure(job_failure{job_errc::wrong_thread});
    }

    const auto& registry = detail::current_scheduler->sanitizer;
    const auto acquisition = registry->acquire(*task, regions);
    if (const auto* error = acquisition.error_if())
    {
        return access_result::failure(*error);
    }

    const auto token = *acquisition.value_if();
    return token == 0 ? access_result::success()
                      : access_result::success(access_guard{registry, token});
}

} // namespace atlas::jobs
