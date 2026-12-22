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
/// @brief Scheduler failure categories, distinct from terminal execution status.
enum class job_errc : std::uint8_t
{
    callback_failed,     ///< Explicit application failure.
    cancelled,           ///< Cooperative cancellation.
    ownership_violation, ///< Declared access outlived its callback.
    delivery_failed,     ///< Notification lost its delivery thread.
    capacity_exceeded,   ///< Insufficient scheduler capacity.
    legacy_exception,    ///< An exception crossed a legacy callback boundary.
    invalid_handle,      ///< No such execution.
    not_ready            ///< Completion has not yet been published.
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
