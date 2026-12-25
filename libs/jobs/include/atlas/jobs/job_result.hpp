/**
 * @file
 * @brief Bounded callback failures and repeatable coordinator observations.
 */
#pragma once
#include <atlas/result/result.hpp>
#include <concepts>
#include <cstdint>
#include <functional>
#include <type_traits>
#include <utility>

namespace atlas::jobs
{
/// @brief Direct/graph execution states; only terminal publication makes results immutable.
enum class job_status : std::uint8_t
{
    /// @brief Admitted work whose prerequisites have not yet made it eligible.
    pending,
    /// @brief Eligible work waiting for a worker or its origin-thread notification turn.
    ready,
    /// @brief Callback execution has started on its assigned thread.
    running,
    /// @brief Successful terminal result after descendants and scoped cleanup finish.
    succeeded,
    /// @brief Terminal real failure retaining its original cause.
    failed,
    /// @brief Body suppressed because its source/prerequisite outcome did not allow execution.
    skipped,
    /// @brief Body has returned while descendants or scoped cleanup still contribute to completion.
    joining,
    /// @brief Terminal cooperative cancellation, distinct from a real callback failure.
    cancelled
};

/// @brief Scheduler failure categories, distinct from terminal execution status.
enum class job_errc : std::uint8_t
{
    callback_failed,      ///< Explicit application failure.
    cancelled,            ///< Cooperative cancellation.
    ownership_violation,  ///< Declared access outlived its callback.
    delivery_failed,      ///< Notification lost its delivery thread.
    capacity_exceeded,    ///< Insufficient scheduler capacity.
    invalid_priority,     ///< A priority outside the configured scheduler queues.
    invalid_handle,       ///< No such execution.
    not_ready,            ///< Completion has not yet been published.
    invalid_callback,     ///< Null function or callback rejected before admission.
    invalid_event,        ///< Unsupported completion event filter.
    invalid_range,        ///< A range policy requires a positive grain and a known mode.
    invalid_name,         ///< A job needs a nonempty diagnostic name.
    invalid_builder,      ///< The graph builder has been moved from.
    dependency_cycle,     ///< The indicated graph node cannot run because of a cycle.
    record_overflow,      ///< The number of retained records exceeds the accounting type.
    stopped,              ///< Shutdown closed admission to new work.
    identity_exhausted,   ///< Direct task IDs cannot be reused within a runtime.
    conflicting_access,   ///< Another live declaration conflicts with the requested region.
    invalid_access,       ///< A region is null, overflows or has an invalid mode.
    invalid_worker_count, ///< A runtime must start at least one worker.
    invalid_sanitizer,    ///< Cache line size must be a positive power of two.
    invalid_scratch,      ///< Scratch block size, budget and upstream must be valid.
    storage_exhausted,    ///< Scheduler publication storage could not be prepared.
    wrong_thread          ///< Waiting on the current thread would deadlock or permit reentry.
};

/// @brief Numeric cause copied without allocating or retaining a callback.
struct job_failure
{
    job_errc code;          ///< Failure category.
    std::uint32_t detail{}; ///< Domain-specific detail supplied by the callback.
    std::uint64_t origin{}; ///< Scheduler-assigned task ID or one-based graph node ID.
};

/// @brief Explicit completion. An empty success carries no diagnostic data.
using job_result = atlas::result<void, job_failure>;

namespace detail
{
/// @brief Legacy callbacks return exactly void. Explicit callbacks cannot unwind.
template <class Function, class... Args>
concept job_invocable = std::invocable<Function&, Args...> &&
                        (std::same_as<std::invoke_result_t<Function&, Args...>, void> ||
                         (std::same_as<std::invoke_result_t<Function&, Args...>, job_result> &&
                          std::is_nothrow_invocable_v<Function&, Args...>));

/// @brief Normalize accepted callbacks and internal scheduling adapters without dropping results.
template <class Function, class... Args>
[[nodiscard]] job_result
invoke_job(Function& function,
           Args&&... args) noexcept(std::is_nothrow_invocable_v<Function&, Args...>)
{
    if constexpr (std::same_as<std::invoke_result_t<Function&, Args...>, void>)
    {
        std::invoke(function, std::forward<Args>(args)...);
        return job_result::success();
    }
    else
    {
        static_assert(std::same_as<std::invoke_result_t<Function&, Args...>, job_result>);
        return std::invoke(function, std::forward<Args>(args)...);
    }
}
} // namespace detail

/// @brief Copyable context-free work for graph snapshots and independent submissions.
class job_callback
{
    std::function<job_result()> body_; ///< Preserve the exact outcome through type erasure.

  public:
    /// @brief An empty callback is rejected before admission.
    job_callback() = default;

    /// @brief Adapt legacy void or nonthrowing job_result callbacks before type erasure.
    template <class Function>
        requires(!std::same_as<std::decay_t<Function>, job_callback> &&
                 detail::job_invocable<std::decay_t<Function>> &&
                 std::is_copy_constructible_v<std::decay_t<Function>>)
    job_callback(Function&& function)
    {
        if constexpr (std::is_pointer_v<std::remove_reference_t<Function>> ||
                      std::same_as<std::decay_t<Function>, std::function<void()>>)
        {
            if (!function)
            {
                return;
            }
        }

        body_ = [function = std::forward<Function>(function)]() mutable
        {
            return detail::invoke_job(function);
        };
    }

    /// @brief Check for a callable before admitting it to the pool.
    explicit operator bool() const noexcept
    {
        return static_cast<bool>(body_);
    }

    /// @brief Invoke the validated callback. Legacy invocations may unwind to the worker boundary.
    [[nodiscard]] job_result operator()() const
    {
        return body_();
    }
};
} // namespace atlas::jobs
