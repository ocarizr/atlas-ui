/**
 * @file
 * @brief Completion-source validation and separately observable listener registration.
 */

#include <atlas/jobs/completion_callbacks.hpp>

#include "callback_mailbox.hpp"
#include "execution_context.hpp"
#include "scheduler_state.hpp"

namespace atlas::jobs
{
/// @brief Determine whether a terminal source outcome satisfies this notification filter.
bool detail::matches(completion_event event, job_status status) noexcept
{
    switch (event)
    {
        case completion_event::complete:
            return true;
        case completion_event::success:
            return status == job_status::succeeded;
        case completion_event::failure:
            return status == job_status::failed;
        case completion_event::cancelled:
            return status == job_status::cancelled;
        case completion_event::skipped:
            return status == job_status::skipped;
    }

    return false;
}

/// @brief Bind notification registration to the source runtime and optional executing scope.
completion_callbacks::completion_callbacks(std::weak_ptr<detail::scheduler> scheduler,
                                           job_priority priority)
    : scheduler_{std::move(scheduler)}, priority_{priority}
{
}

/// @brief Validate source ownership and origin affinity, then attach a separately observable
/// notification task.
task_handle completion_callbacks::subscribe(const task_handle& source, job_label label,
                                            detail::callback_body body) const
{
    if (priority_ > job_priority::background)
    {
        return task_handle{job_errc::invalid_priority};
    }

    auto runtime = scheduler_.lock();
    if (!runtime)
    {
        return task_handle{job_errc::stopped};
    }

    if (runtime->initialization_error)
    {
        return task_handle{*runtime->initialization_error};
    }

    if (!source.state_ || source.state_->owner.lock() != runtime->identity)
    {
        return task_handle{job_errc::invalid_handle};
    }

    if (source.state_->creator_thread != detail::current_thread_identity())
    {
        return task_handle{job_errc::wrong_thread};
    }

    if (source.state_->creator)
    {
        if (detail::current_scheduler != runtime.get() || !detail::current_task ||
            detail::current_task->id != source.state_->creator)
        {
            return task_handle{job_errc::wrong_thread};
        }
    }

    std::shared_ptr<detail::task_state> parent;
    if (source.state_->creator && detail::current_task &&
        detail::current_scheduler == runtime.get())
    {
        parent = detail::current_task->marker->task.lock();
    }

    if (label.name.empty())
    {
        return task_handle{job_errc::invalid_name};
    }

    auto target = runtime->current_mailbox(true);
    if (!target)
    {
        return task_handle{job_errc::wrong_thread};
    }

    const job_options options{parent ? parent->options.priority : priority_, {}};
    return runtime->submit_task(std::move(label), std::move(body), std::span{&source, 1}, parent,
                                options, std::move(target));
}
} // namespace atlas::jobs
