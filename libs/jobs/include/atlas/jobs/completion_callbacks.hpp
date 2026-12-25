/**
 * @file
 * @brief Outcome-filtered notifications with explicit origin-thread affinity.
 */

#pragma once

#include <atlas/jobs/task_handle.hpp>

#include <concepts>
#include <functional>
#include <type_traits>
#include <utility>

namespace atlas::jobs
{
/// @brief Executor-created callback scope; valid only on its executing thread while the body
/// remains open.
///
/// Never retain this context for use on another thread or after body return. Independent roots and
/// continuations do not inherit parent input lifetime; attached children do.
class job_context;
/// @brief Copyable non-owning scheduling client of one application-owned pool.
///
/// This weak client does not extend runtime lifetime. Roots use their own policy and owned data;
/// callers retain borrowed targets through completion.
class job_dispatcher;

/// @brief Terminal source-result filters for separately observable origin-thread notifications.
enum class completion_event : std::uint8_t
{
    /// @brief Observe every terminal result of the completed source.
    complete,
    /// @brief Observe only successful source completion.
    success,
    /// @brief Observe only a failed source result.
    failure,
    /// @brief Terminal cooperative cancellation, distinct from a real callback failure.
    cancelled,
    /// @brief Body suppressed because its source/prerequisite outcome did not allow execution.
    skipped
};

namespace detail
{
/// @brief Type-erased notification body retained until origin-affine delivery/cleanup.
using callback_body = std::function<job_result(job_context&)>;
/// @brief Determine whether a terminal source outcome satisfies this notification filter.
///
/// @param event Terminal outcome filter; notification failures never replace source outcomes.
/// @param status Published terminal status to compare against the filter.
bool matches(completion_event event, job_status status) noexcept;

/// @brief Stateless callable object or pointer to a free function; closures carrying state are
/// rejected.
template <typename Function>
concept empty_callable =
    std::is_empty_v<Function> ||
    (std::is_pointer_v<Function> && std::is_function_v<std::remove_pointer_t<Function>>);

/// @brief Capture-free notification accepting its context and immutable completed source handle.
template <typename Function>
concept completion_function =
    empty_callable<Function> && job_invocable<Function, job_context&, const task_handle&>;

/// @brief Capture-free notification additionally receiving its explicit retained input.
template <typename Function, typename Data>
concept completion_data_function =
    empty_callable<Function> && job_invocable<Function, job_context&, const task_handle&, Data&>;

/// @brief Capture-free objects are always present. Free function pointers can be null.
template <typename Function> constexpr bool supplied(const Function& function) noexcept
{
    if constexpr (std::is_pointer_v<Function>)
    {
        return function != nullptr;
    }
    else
    {
        return true;
    }
}

/// @brief Retain the completed source and explicit notification input, invoking only the selected
/// outcome filter.
///
/// @param event Terminal outcome filter; notification failures never replace source outcomes.
/// @param source Completed-source handle belonging to the originating runtime/thread.
/// @param function Capture-free callback invoked with an executor-created context.
template <completion_function Function>
callback_body bind_callback(completion_event event, task_handle source, Function function)
{
    return [event, source = std::move(source),
            function = std::move(function)](job_context& context) mutable
    {
        if (const auto status = source.status(); status && matches(event, *status))
        {
            return invoke_job(function, context, std::as_const(source));
        }

        return job_result::success();
    };
}

/// @brief Retain the completed source and explicit notification input, invoking only the selected
/// outcome filter.
///
/// @param event Terminal outcome filter; notification failures never replace source outcomes.
/// @param source Completed-source handle belonging to the originating runtime/thread.
/// @param data Explicit input retained until this scope and attached descendants finish; borrowed
/// targets must remain valid.
/// @param function Capture-free callback invoked with an executor-created context.
template <typename Data, typename Function>
    requires completion_data_function<Function, Data>
callback_body bind_callback(completion_event event, task_handle source, Data data,
                            Function function)
{

    if constexpr (std::is_trivially_copyable_v<Data> && std::is_copy_constructible_v<Data> &&
                  std::is_trivially_copyable_v<Function> &&
                  std::is_copy_constructible_v<Function> &&
                  // A borrowed pointer intentionally counts its pointer storage, not its target.
                  // NOLINTNEXTLINE(bugprone-sizeof-expression)
                  sizeof(Data) <= sizeof(void*) && alignof(Data) <= alignof(void*) &&
                  sizeof(Function) <= sizeof(void*) && alignof(Function) <= alignof(void*))
    {
        return [event, source = std::move(source), data = std::move(data),
                function = std::move(function)](job_context& context) mutable
        {
            if (const auto status = source.status(); status && matches(event, *status))
            {
                return invoke_job(function, context, std::as_const(source), data);
            }

            return job_result::success();
        };
    }

    else
    {
        /// @brief Explicit callback input and function retained together until scoped cleanup.
        struct payload
        {
            /// @brief Borrowed region address or explicit owned payload.
            Data data;
            /// @brief Capture-free callable retained with its explicit payload.
            Function function;
        };

        auto owned = std::make_shared<payload>(payload{std::move(data), std::move(function)});
        return [event, source = std::move(source), owned = std::move(owned)](job_context& context)
        {
            if (const auto status = source.status(); status && matches(event, *status))
            {
                return invoke_job(owned->function, context, source, owned->data);
            }

            return job_result::success();
        };
    }
}
} // namespace detail

/// @brief Origin-thread notification registrar; source results and notification outcomes remain
/// independent.
/// Registration shares the pool's record budget and can report capacity_exceeded even for
/// terminal sources or nonmatching filters. Rejection releases listener input without changing
/// source outcomes or existing listeners; registration never invokes the listener inline.
class completion_callbacks
{
  public:
    /// @brief Register an origin-thread notification for the selected terminal outcome filter.
    ///
    /// @param event Terminal outcome filter; notification failures never replace source outcomes.
    /// @param source Completed-source handle belonging to the originating runtime/thread.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <detail::completion_function Function>
    task_handle on(completion_event event, const task_handle& source, job_label label,
                   Function function) const
    {
        if (event > completion_event::skipped)
        {
            return task_handle{job_errc::invalid_event};
        }

        if (!detail::supplied(function))
        {
            return task_handle{job_errc::invalid_callback};
        }

        return subscribe(source, std::move(label),
                         detail::bind_callback(event, source, std::move(function)));
    }

    /// @brief Register an origin-thread notification for the selected terminal outcome filter.
    ///
    /// @param event Terminal outcome filter; notification failures never replace source outcomes.
    /// @param source Completed-source handle belonging to the originating runtime/thread.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param data Input value retained by the newly submitted task and its attached descendants;
    /// borrowed targets must independently remain valid through that task completion.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <typename Data, typename Function>
        requires detail::completion_data_function<Function, Data>
    task_handle on(completion_event event, const task_handle& source, job_label label, Data data,
                   Function function) const
    {
        if (event > completion_event::skipped)
        {
            return task_handle{job_errc::invalid_event};
        }

        if (!detail::supplied(function))
        {
            return task_handle{job_errc::invalid_callback};
        }

        return subscribe(
            source, std::move(label),
            detail::bind_callback(event, source, std::move(data), std::move(function)));
    }

    /// @brief Register a notification for every terminal source result, including failure,
    /// cancellation and skips.
    ///
    /// @param source Completed-source handle belonging to the originating runtime/thread.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <detail::completion_function Function>
    task_handle on_complete(const task_handle& source, job_label label, Function function) const
    {
        return on(completion_event::complete, source, std::move(label), std::move(function));
    }

    /// @brief Register a notification for every terminal source result, including failure,
    /// cancellation and skips.
    ///
    /// @param source Completed-source handle belonging to the originating runtime/thread.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param data Input value retained by the newly submitted task and its attached descendants;
    /// borrowed targets must independently remain valid through that task completion.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <typename Data, typename Function>
        requires detail::completion_data_function<Function, Data>
    task_handle on_complete(const task_handle& source, job_label label, Data data,
                            Function function) const
    {
        return on(completion_event::complete, source, std::move(label), std::move(data),
                  std::move(function));
    }

    /// @brief Register a notification only for successful source completion.
    ///
    /// @param source Completed-source handle belonging to the originating runtime/thread.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <detail::completion_function Function>
    task_handle on_success(const task_handle& source, job_label label, Function function) const
    {
        return on(completion_event::success, source, std::move(label), std::move(function));
    }

    /// @brief Register a notification only for successful source completion.
    ///
    /// @param source Completed-source handle belonging to the originating runtime/thread.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param data Input value retained by the newly submitted task and its attached descendants;
    /// borrowed targets must independently remain valid through that task completion.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <typename Data, typename Function>
        requires detail::completion_data_function<Function, Data>
    task_handle on_success(const task_handle& source, job_label label, Data data,
                           Function function) const
    {
        return on(completion_event::success, source, std::move(label), std::move(data),
                  std::move(function));
    }

    /// @brief Register a notification only for a failed source; notification failures remain
    /// separate.
    ///
    /// @param source Completed-source handle belonging to the originating runtime/thread.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <detail::completion_function Function>
    task_handle on_failure(const task_handle& source, job_label label, Function function) const
    {
        return on(completion_event::failure, source, std::move(label), std::move(function));
    }

    /// @brief Register a notification only for a failed source; notification failures remain
    /// separate.
    ///
    /// @param source Completed-source handle belonging to the originating runtime/thread.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param data Input value retained by the newly submitted task and its attached descendants;
    /// borrowed targets must independently remain valid through that task completion.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <typename Data, typename Function>
        requires detail::completion_data_function<Function, Data>
    task_handle on_failure(const task_handle& source, job_label label, Data data,
                           Function function) const
    {
        return on(completion_event::failure, source, std::move(label), std::move(data),
                  std::move(function));
    }

    /// @brief Register a notification only for cooperative cancellation of the source.
    ///
    /// @param source Completed-source handle belonging to the originating runtime/thread.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <detail::completion_function Function>
    task_handle on_cancelled(const task_handle& source, job_label label, Function function) const
    {
        return on(completion_event::cancelled, source, std::move(label), std::move(function));
    }

    /// @brief Register a notification only for cooperative cancellation of the source.
    ///
    /// @param source Completed-source handle belonging to the originating runtime/thread.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param data Input value retained by the newly submitted task and its attached descendants;
    /// borrowed targets must independently remain valid through that task completion.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <typename Data, typename Function>
        requires detail::completion_data_function<Function, Data>
    task_handle on_cancelled(const task_handle& source, job_label label, Data data,
                             Function function) const
    {
        return on(completion_event::cancelled, source, std::move(label), std::move(data),
                  std::move(function));
    }

    /// @brief Register a notification only when a failed/cancelled prerequisite suppressed the
    /// source body.
    ///
    /// @param source Completed-source handle belonging to the originating runtime/thread.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <detail::completion_function Function>
    task_handle on_skipped(const task_handle& source, job_label label, Function function) const
    {
        return on(completion_event::skipped, source, std::move(label), std::move(function));
    }

    /// @brief Register a notification only when a failed/cancelled prerequisite suppressed the
    /// source body.
    ///
    /// @param source Completed-source handle belonging to the originating runtime/thread.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param data Input value retained by the newly submitted task and its attached descendants;
    /// borrowed targets must independently remain valid through that task completion.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <typename Data, typename Function>
        requires detail::completion_data_function<Function, Data>
    task_handle on_skipped(const task_handle& source, job_label label, Data data,
                           Function function) const
    {
        return on(completion_event::skipped, source, std::move(label), std::move(data),
                  std::move(function));
    }

  private:
    friend class job_dispatcher;
    friend class job_context;
    /// @brief Bind notification registration to the source runtime and optional executing scope.
    completion_callbacks(std::weak_ptr<detail::scheduler> scheduler, job_priority priority);
    /// @brief Validate source ownership and origin affinity, then attach a separately observable
    /// notification task.
    ///
    /// @param source Completed-source handle belonging to the originating runtime/thread.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param body Owned notification callable retained until delivery or cleanup.
    task_handle subscribe(const task_handle& source, job_label label,
                          detail::callback_body body) const;
    /// @brief Weak reference to the shared runtime; this client never creates a worker pool.
    std::weak_ptr<detail::scheduler> scheduler_;
    /// @brief Effective weighted dispatch class; it does not imply callback preemption.
    job_priority priority_;
};
} // namespace atlas::jobs
