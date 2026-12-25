/**
 * @file
 * @brief Retained direct-task outcomes, timing and coordinator observation.
 */

#include <atlas/jobs/execution.hpp>
#include <atlas/jobs/task_handle.hpp>

#include "execution_context.hpp"
#include "scheduler_state.hpp"
#include "task_state.hpp"

namespace atlas::jobs
{
/// @brief Create an empty handle or retain a direct task's execution result.
task_handle::task_handle(std::shared_ptr<detail::task_state> state) : state_{std::move(state)}
{
}

/// @brief Read this task's effective scheduling class; categories do not set priority.
std::optional<job_priority> task_handle::priority() const noexcept
{
    if (!state_)
    {
        return std::nullopt;
    }

    return state_->options.priority;
}

/// @brief Read the current execution status; terminal status publishes immutable results.
std::optional<job_status> task_handle::status() const noexcept
{
    if (!state_)
    {
        return std::nullopt;
    }

    return state_->status.load(std::memory_order_acquire);
}

/// @brief Report whether the task has published a terminal outcome without waiting.
bool task_handle::ready() const noexcept
{
    return state_ && detail::terminal(state_->status.load(std::memory_order_acquire));
}

/// @brief Borrow the task's diagnostic label for as long as its handle remains alive.
std::string_view task_handle::name() const noexcept
{
    return state_ ? std::string_view{state_->name} : std::string_view{};
}

/// @brief Terminal publication freezes the ancestry and protects the borrowed diagnostic name.
std::string_view task_handle::failure_name() const noexcept
{
    if (!state_ || !detail::terminal(state_->status.load(std::memory_order_acquire)) ||
        !state_->outcome)
    {
        return {};
    }

    return (state_->failure_source ? state_->failure_source : state_)->name;
}

/// @brief Wait without translating task errors into exceptions.
job_result task_handle::wait_result() const
{
    if (!is_coordinator_thread())
    {
        return job_result::failure(job_failure{job_errc::wrong_thread});
    }

    if (!state_)
    {
        return job_result::failure(job_failure{rejection_});
    }

    const auto joined = wait_until_ready();
    return joined ? joined->outcome.result() : job_result::failure(job_failure{job_errc::stopped});
}

/// @brief Only a terminal acquire permits reading the immutable result.
job_result task_handle::outcome() const noexcept
{
    if (!state_)
    {
        return job_result::failure(job_failure{rejection_});
    }

    if (!detail::terminal(state_->status.load(std::memory_order_acquire)))
    {
        return job_result::failure(job_failure{job_errc::not_ready});
    }

    return state_->outcome.result();
}

/// @brief Pump the coordinator's mailbox until terminal publication.
std::shared_ptr<detail::task_state> task_handle::wait_until_ready() const
{
    // Terminal publication already releases the payload and makes result fields
    // visible. A completed handle needs neither a pool lock nor a second signal.
    if (ready())
    {
        return state_;
    }

    // Pending waits pump arbitrary origin callbacks. Retain the actual task across
    // reentrancy rather than borrowing the wrapper's mutable shared_ptr member.
    auto task = state_;
    if (auto runtime = task->runtime.lock())
    {
        runtime->wait_for(task);
    }
    else if (!detail::terminal(task->status.load(std::memory_order_acquire)))
    {
        return {};
    }

    return task;
}

/// @brief Return terminal dependency, queue, execution, join and total durations.
std::optional<task_timing> task_handle::timing() const noexcept
{
    if (!ready())
    {
        return std::nullopt;
    }

    return state_->timing;
}

/// @brief Return the runtime-local identity used to correlate direct-task diagnostics.
std::uint64_t task_handle::id() const noexcept
{
    return state_ ? state_->id : 0;
}

/// @brief Borrow the diagnostic category associated with this task or create its logging backend.
std::string_view task_handle::category() const noexcept
{
    return state_ ? std::string_view{state_->category} : std::string_view{};
}

/// @brief Read terminal scratch allocation statistics after scoped cleanup completes.
std::optional<scratch_statistics> task_handle::scratch_usage() const noexcept
{
    if (!ready())
    {
        return std::nullopt;
    }

    return state_->scratch_usage;
}
} // namespace atlas::jobs
