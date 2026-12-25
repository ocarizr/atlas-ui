/**
 * @file
 * @brief Retained direct-task outcomes, timing and coordinator observation.
 */

#pragma once

#include <atlas/jobs/job_graph.hpp>
#include <atlas/jobs/job_trace.hpp>

#include <chrono>
#include <memory>
#include <optional>
#include <string_view>

namespace atlas::jobs
{

namespace detail
{
/// @brief Retained direct-task result and join/dependency state; terminal status publishes
/// immutable outcomes.
struct task_state;
/// @brief Protected worker-pool state shared by direct dispatch, legacy graphs and notification
/// delivery.
struct scheduler;
} // namespace detail

/// @brief Terminal durations separating prerequisite, ready queue, body and descendant-join costs.
struct task_timing
{
    /// @brief Time between submission and prerequisite eligibility.
    std::chrono::nanoseconds dependency_wait;
    /// @brief Time spent eligible but waiting for execution.
    std::chrono::nanoseconds queue_wait;
    /// @brief Time spent inside the callback body, excluding descendant join time.
    std::chrono::nanoseconds execution;
    /// @brief Time between body return and final scoped completion.
    std::chrono::nanoseconds join;
    /// @brief End-to-end duration from admission through terminal scoped cleanup.
    std::chrono::nanoseconds total;
};

/// @brief Retained direct-task result; owned input is cleaned before terminal publication.
///
/// An empty handle is invalid for observation. Coordinator waits return stable failures and may
/// pump origin-thread notifications; body cleanup precedes terminal publication.
/// Copies retain the same result and admission reservation, including after runtime destruction.
/// Waiting does not release that storage; other dependency/failure owners can retain it after the
/// last user handle is dropped. Dropping a handle does not cancel accepted work.
class task_handle
{
  public:
    /// @brief Create an empty handle or retain a direct task's execution result.
    task_handle() = default;

    /// @brief Check whether work was published without waiting for the callback.
    [[nodiscard]] job_result admission() const noexcept
    {
        return state_ ? job_result::success() : job_result::failure(job_failure{rejection_});
    }

    /// @brief Pump coordinator notifications until completion and return the stable result.
    /// Empty handles report invalid_handle. Waiting from a worker or callback is a contract error.
    [[nodiscard]] job_result wait_result() const;
    /// @brief Poll without blocking. Pre-admission rejections retain their specific cause.
    [[nodiscard]] job_result outcome() const noexcept;
    /// @brief Report whether a valid task published its terminal outcome.
    /// Unadmitted handles have no priority or status. Labels are empty and the ID is zero.
    [[nodiscard]] bool ready() const noexcept;
    /// @brief Read the current execution status; terminal status publishes immutable results.
    [[nodiscard]] std::optional<job_status> status() const noexcept;
    /// @brief Borrow the task's diagnostic label for as long as its handle remains alive.
    [[nodiscard]] std::string_view name() const noexcept;
    /// @brief Borrow the selected failure name while this handle retains the joined scope.
    /// Empty for unknown, unfinished or successful tasks.
    [[nodiscard]] std::string_view failure_name() const noexcept;
    /// @brief Durations become available only after terminal publication.
    [[nodiscard]] std::optional<task_timing> timing() const noexcept;
    /// @brief Return the runtime-local identity used to correlate direct-task diagnostics.
    [[nodiscard]] std::uint64_t id() const noexcept;
    /// @brief Read this task's effective scheduling class; categories do not set priority.
    [[nodiscard]] std::optional<job_priority> priority() const noexcept;
    /// @brief Borrow the diagnostic category for as long as this handle retains the task.
    [[nodiscard]] std::string_view category() const noexcept;
    /// @brief Read terminal scratch allocation statistics after scoped cleanup completes.
    [[nodiscard]] std::optional<scratch_statistics> scratch_usage() const noexcept;

  private:
    friend struct detail::scheduler;
    friend class job_context;
    friend class completion_callbacks;
    friend class job_dispatcher;

    /// @brief Rejections carry a reason without reserving an identity or allocating task state.
    explicit task_handle(job_errc rejection) noexcept : rejection_(rejection)
    {
    }

    job_errc rejection_ = job_errc::invalid_handle; ///< Used only when no state was admitted.
    /// @brief Create an empty handle or retain a direct task's execution result.
    explicit task_handle(std::shared_ptr<detail::task_state> state);
    /// @brief Retain the waited state even if a pumped notification resets the public wrapper.
    [[nodiscard]] std::shared_ptr<detail::task_state> wait_until_ready() const;
    /// @brief Retained execution result/state used by this handle or adapter.
    std::shared_ptr<detail::task_state> state_;
};
} // namespace atlas::jobs
