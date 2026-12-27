/**
 * @file
 * @brief Direct root/child/continuation dispatch and executor-created context contracts.
 */

#pragma once

#include <atlas/jobs/completion_callbacks.hpp>
#include <atlas/jobs/job_sanitizer.hpp>
#include <atlas/jobs/task_handle.hpp>

#include <algorithm>
#include <array>
#include <concepts>
#include <functional>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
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
/// @brief Application-owned persistent CPU worker pool; inject dispatchers instead of creating
/// consumer pools.
///
/// External producers must stop before destruction. Jobs, notifications and terminal observers must
/// not wait or shut down the pool. Shutdown drains accepted contexts and allows their attached
/// children.
class job_system;

/// @brief Stateless job receiving its context and an explicit mutable payload.
template <typename Function, typename Data>
concept job_function =
    detail::empty_callable<Function> && detail::job_invocable<Function, job_context&, Data&>;

/// @brief Stateless job receiving only the executor-created context.
template <typename Function>
concept context_function =
    detail::empty_callable<Function> && detail::job_invocable<Function, job_context&>;

namespace detail
{
/// @brief Type-erased executor callback; explicit input ownership is established before admission.
using task_body = std::function<job_result(job_context&)>;
/// @brief Bounded stack staging amortizes publication without changing logical chunk identity.
inline constexpr std::size_t ready_batch_capacity = 8;

/// @brief One ready child prepared by the built-in range adapter, without prerequisites.
struct ready_task
{
    job_label label{""}; ///< Child owns its diagnostic name and category through observation.
    task_body body;      ///< Bound input prepared outside scheduler publication locks.
};

/// @brief Internal range adapter borrows scope labels and stages ready children in bounded groups.
struct range_access
{
    /// @brief Borrow immutable labels while the active callback and its descendants live.
    static std::pair<std::string_view, std::string_view> label(const job_context& context);
    /// @brief Prepare children in bounded groups with a synchronously borrowed producer.
    [[nodiscard]] static job_result submit(const job_context& context, std::size_t count,
                                           const std::function<ready_task()>& next);
};

/// @brief Retain explicit input with its capture-free function until scoped execution cleanup.
///
/// @param data Explicit input retained until this scope and attached descendants finish; borrowed
/// targets must remain valid.
/// @param function Capture-free callback invoked with an executor-created context.
template <typename Data, typename Function> task_body bind_job(Data data, Function function)
{
    if (!supplied(function))
    {
        return {};
    }

    // Borrowed/scalar payloads need no separately shared stable storage. Keep
    // nontrivial ownership and large/overaligned data on the existing path.
    if constexpr (std::is_trivially_copyable_v<Data> && std::is_copy_constructible_v<Data> &&
                  std::is_trivially_copyable_v<Function> &&
                  std::is_copy_constructible_v<Function> &&
                  // A borrowed pointer intentionally counts its pointer storage, not its target.
                  // NOLINTNEXTLINE(bugprone-sizeof-expression)
                  sizeof(Data) <= 5 * sizeof(void*) && alignof(Data) <= alignof(void*) &&
                  sizeof(Function) <= sizeof(void*) && alignof(Function) <= alignof(void*))
    {
        return
            [data = std::move(data), function = std::move(function)](job_context& context) mutable
        {
            return invoke_job(function, context, data);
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
        return [owned = std::move(owned)](job_context& context)
        {
            return invoke_job(owned->function, context, owned->data);
        };
    }
}

/// @brief Validate and adapt a capture-free context-only callback.
///
/// @param function Capture-free callback invoked with an executor-created context.
template <context_function Function> task_body bind_context(Function function)
{
    if (!supplied(function))
    {
        return {};
    }

    return [function = std::move(function)](job_context& context) mutable
    {
        return invoke_job(function, context);
    };
}
} // namespace detail

/// A non-owning client of the application's one worker pool. Obtain by injection.
/// Submission methods share the pool's record budget and report capacity_exceeded when
/// a complete request does not fit. Rejected input is released without publishing work.
/// Completed result handles and dependency markers can continue to consume capacity.
class job_dispatcher
{
  public:
    /// @brief Return the origin-thread registration interface for completion notifications.
    [[nodiscard]] completion_callbacks callbacks() const;
    /// @brief Reject unsupported priorities without changing this dispatcher or publishing work.
    [[nodiscard]] std::optional<job_dispatcher>
    try_with_options(job_options options) const noexcept;
    /// @brief Create a non-owning dispatch view with explicit priority and cooperative cancellation
    /// policy.
    ///
    /// @param options Explicit validated configuration/policy for this instance.
    [[nodiscard]] job_dispatcher with_options(job_options options) const;

    /// @brief Dispatch an independent root on the shared worker pool; it does not inherit a
    /// caller's child lifetime.
    ///
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <context_function Function> task_handle run(job_label label, Function function) const
    {
        return submit(std::move(label), detail::bind_context(std::move(function)), {});
    }

    /// @brief Dispatch work only after every prerequisite succeeds; failed prerequisites suppress
    /// its body.
    ///
    /// @param prerequisite Earlier task that must complete successfully before this body may run.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <context_function Function>
    task_handle after(const task_handle& prerequisite, job_label label, Function function) const
    {
        return after(std::span{&prerequisite, 1}, std::move(label), std::move(function));
    }

    /// @brief Dispatch work only after every prerequisite succeeds; failed prerequisites suppress
    /// its body.
    ///
    /// @param prerequisites Earlier tasks whose successful completion makes this body eligible.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <context_function Function>
    task_handle after(std::span<const task_handle> prerequisites, job_label label,
                      Function function) const
    {
        return submit(std::move(label), detail::bind_context(std::move(function)), prerequisites);
    }

    /// @brief Dispatch work only after every prerequisite succeeds; failed prerequisites suppress
    /// its body.
    ///
    /// @param prerequisites Earlier tasks whose successful completion makes this body eligible.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <context_function Function>
    task_handle after(std::initializer_list<task_handle> prerequisites, job_label label,
                      Function function) const
    {
        return after(std::span{prerequisites.begin(), prerequisites.size()}, std::move(label),
                     std::move(function));
    }

    /// @brief Dispatch an independent root on the shared worker pool; it does not inherit a
    /// caller's child lifetime.
    ///
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param data Input value retained by the newly submitted task and its attached descendants;
    /// borrowed targets must independently remain valid through that task completion.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <typename Data, typename Function>
        requires job_function<Function, Data>
    task_handle run(job_label label, Data data, Function function) const
    {
        return submit(std::move(label), detail::bind_job(std::move(data), std::move(function)), {});
    }

    /// @brief Dispatch work only after every prerequisite succeeds; failed prerequisites suppress
    /// its body.
    ///
    /// @param prerequisite Earlier task that must complete successfully before this body may run.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param data Input value retained by the newly submitted task and its attached descendants;
    /// borrowed targets must independently remain valid through that task completion.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <typename Data, typename Function>
        requires job_function<Function, Data>
    task_handle after(const task_handle& prerequisite, job_label label, Data data,
                      Function function) const
    {
        return after(std::span{&prerequisite, 1}, std::move(label), std::move(data),
                     std::move(function));
    }

    /// @brief Dispatch work only after every prerequisite succeeds; failed prerequisites suppress
    /// its body.
    ///
    /// @param prerequisites Earlier tasks whose successful completion makes this body eligible.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param data Input value retained by the newly submitted task and its attached descendants;
    /// borrowed targets must independently remain valid through that task completion.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <typename Data, typename Function>
        requires job_function<Function, Data>
    task_handle after(std::span<const task_handle> prerequisites, job_label label, Data data,
                      Function function) const
    {
        return submit(std::move(label), detail::bind_job(std::move(data), std::move(function)),
                      prerequisites);
    }

    /// @brief Dispatch work only after every prerequisite succeeds; failed prerequisites suppress
    /// its body.
    ///
    /// @param prerequisites Earlier tasks whose successful completion makes this body eligible.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param data Input value retained by the newly submitted task and its attached descendants;
    /// borrowed targets must independently remain valid through that task completion.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <typename Data, typename Function>
        requires job_function<Function, Data>
    task_handle after(std::initializer_list<task_handle> prerequisites, job_label label, Data data,
                      Function function) const
    {
        return after(std::span{prerequisites.begin(), prerequisites.size()}, std::move(label),
                     std::move(data), std::move(function));
    }

    /// @brief Create a named fan-in task that completes after its prerequisites succeed.
    ///
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param prerequisites Earlier tasks whose successful completion makes this body eligible.
    task_handle fence(job_label label, std::span<const task_handle> prerequisites) const;
    /// @brief Create a named fan-in task that completes after its prerequisites succeed.
    ///
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param prerequisites Earlier tasks whose successful completion makes this body eligible.
    task_handle fence(job_label label, std::initializer_list<task_handle> prerequisites) const;

    /// @brief Split a borrowed span into disjoint grains and return a handle joining every admitted
    /// chunk.
    ///
    /// Inspect admission() for a rejected root. Later chunk rejection fails
    /// the returned scope after accepted chunks join. Partial writes remain visible.
    ///
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param values Borrowed range; keep its elements alive until the returned handle joins all
    /// chunks.
    /// @param grain Positive maximum elements per dispatched chunk.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <typename T, typename Function>
        requires job_function<Function, std::span<T>>
    task_handle parallel_for(job_label label, std::span<T> values, std::size_t grain,
                             Function function) const;

    /// @brief Schedule a borrowed range using an explicit grain and execution policy.
    /// @param label Owned diagnostic scope name.
    /// @param values Borrowed input retained by the caller through all descendant joins.
    /// @param policy Positive maximum callback size and explicit execution mode.
    /// @param function Capture-free callback invoked on a worker with declared chunk access.
    template <typename T, typename Function>
        requires job_function<Function, std::span<T>>
    task_handle parallel_for(job_label label, std::span<T> values, range_policy policy,
                             Function function) const;

    /// @brief Admit a continuation or return a handle with a synchronous rejection.
    template <context_function Function>
    [[nodiscard]] task_handle try_after(std::span<const task_handle> prerequisites, job_label label,
                                        Function function) const
    {
        return submit_checked(std::move(label), detail::bind_context(std::move(function)),
                              prerequisites);
    }

    /// @brief Retain explicit input only for successfully admitted work.
    template <typename Data, typename Function>
        requires job_function<Function, Data>
    [[nodiscard]] task_handle try_after(std::span<const task_handle> prerequisites, job_label label,
                                        Data data, Function function) const
    {
        return submit_checked(std::move(label),
                              detail::bind_job(std::move(data), std::move(function)),
                              prerequisites);
    }

    /// @brief Convenience form for a single dependency.
    template <typename... Args>
    [[nodiscard]] task_handle try_after(const task_handle& prerequisite, job_label label,
                                        Args... args) const
    {
        return try_after(std::span{&prerequisite, 1}, std::move(label), std::move(args)...);
    }

    /// @brief Join prerequisites or report a synchronous refusal.
    [[nodiscard]] task_handle try_fence(job_label label,
                                        std::span<const task_handle> prerequisites) const;

    /// @brief Join the listed prerequisites with checked admission.
    [[nodiscard]] task_handle try_fence(job_label label,
                                        std::initializer_list<task_handle> prerequisites) const
    {
        return try_fence(std::move(label), std::span{prerequisites.begin(), prerequisites.size()});
    }

    /// @brief Admit a root or return a handle with a synchronous rejection.
    template <context_function Function>
    [[nodiscard]] task_handle try_run(job_label label, Function function) const
    {
        return submit_checked(std::move(label), detail::bind_context(std::move(function)));
    }

    /// @brief Retain explicit input only for successfully admitted work.
    template <typename Data, typename Function>
        requires job_function<Function, Data>
    [[nodiscard]] task_handle try_run(job_label label, Data data, Function function) const
    {
        return submit_checked(std::move(label),
                              detail::bind_job(std::move(data), std::move(function)));
    }

    /// @brief Check root admission and join a bounded set of disjoint chunks.
    template <typename T, typename Function>
        requires job_function<Function, std::span<T>>
    [[nodiscard]] task_handle try_parallel_for(job_label label, std::span<T> values,
                                               range_policy policy, Function function) const
    {
        return range_root(std::move(label), values, policy, std::move(function), true);
    }

    /// @brief Select chunked execution with a positive grain and checked admission.
    template <typename T, typename Function>
        requires job_function<Function, std::span<T>>
    [[nodiscard]] task_handle try_parallel_for(job_label label, std::span<T> values,
                                               std::size_t grain, Function function) const
    {
        return try_parallel_for(std::move(label), values, range_policy{grain}, std::move(function));
    }

  private:
    friend class job_system;
    friend class job_context;
    /// @brief Normalize checked and legacy ranges before creating the root.
    template <typename T, typename Function>
        requires job_function<Function, std::span<T>>
    task_handle range_root(job_label label, std::span<T> values, range_policy policy,
                           Function function, bool checked) const;

    /// @brief Validate admission before publishing any links.
    task_handle submit_checked(job_label label, detail::task_body body,
                               std::span<const task_handle> prerequisites = {},
                               const std::shared_ptr<detail::task_state>& parent = {}) const;

    /// @brief Bind a non-owning client to an existing shared pool.
    explicit job_dispatcher(std::weak_ptr<detail::scheduler> scheduler);
    /// @brief Validate the shared runtime and admit a root or explicit parent-linked task with this
    /// client's policy.
    ///
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param body Owned callable retained until execution and joined cleanup.
    /// @param prerequisites Earlier tasks whose successful completion makes this body eligible.
    /// @param parent Optional parent scope whose completion joins this task.
    task_handle submit(job_label label, detail::task_body body,
                       std::span<const task_handle> prerequisites,
                       const std::shared_ptr<detail::task_state>& parent = {}) const;
    /// @brief Weak reference to the shared runtime; this client never creates a worker pool.
    std::weak_ptr<detail::scheduler> scheduler_;
    /// @brief Immutable policy/configuration retained by this object.
    job_options options_;
};

/// Executor-created capability: children join this job, including grandchildren.
/// Context operations require the originating callback on its executing thread.
/// Children share the runtime's record budget. Check admission() to detect a refused child.
/// Return its failure from the parent to report an incomplete fan-out after accepted children join.
class job_context
{
  public:
    /// @brief Return the origin-thread registration interface for completion notifications.
    [[nodiscard]] completion_callbacks callbacks() const;
    /// @brief Inspect this scope's cooperative cancellation token without cancelling running code
    /// forcibly.
    [[nodiscard]] bool stop_requested() const;
    /// @brief Observe cancellation or wrong-thread use without unwinding a callback.
    [[nodiscard]] job_result cancellation() const noexcept;
    /// @brief Read this task's effective scheduling class; categories do not set priority.
    [[nodiscard]] std::optional<job_priority> priority() const noexcept;
    /// @brief Null outside the active callback. Storage stays owned by the joined task.
    [[nodiscard]] scratch_allocator* try_scratch() const;
    /// @brief Retain a successful registration for the complete access period.
    [[nodiscard]] atlas::result<access_guard, job_failure>
    try_access(std::span<const memory_access> regions) const;

    /// @brief Register a group atomically or report a refusal before accessing any memory.
    [[nodiscard]] atlas::result<access_guard, job_failure>
    try_access(std::initializer_list<memory_access> regions) const
    {
        return try_access(std::span{regions.begin(), regions.size()});
    }

    /// @brief Register one region, checking even in builds without conflict diagnostics.
    [[nodiscard]] atlas::result<access_guard, job_failure> try_access(memory_access region) const
    {
        return try_access(std::span{&region, 1});
    }

    /// @brief Return an independent default-policy client of the same pool; it does not attach new
    /// roots to this scope.
    [[nodiscard]] std::optional<job_dispatcher> dispatcher() const;

    /// @brief Dispatch an independent success-gated continuation after this task and its
    /// descendants finish.
    ///
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <context_function Function>
    task_handle continue_with(job_label label, Function function) const
    {
        return continue_task(std::move(label), detail::bind_context(std::move(function)));
    }

    /// @brief Dispatch an independent success-gated continuation after this task and its
    /// descendants finish.
    ///
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param data Input value retained by the newly submitted task and its attached descendants;
    /// borrowed targets must independently remain valid through that task completion.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <typename Data, typename Function>
        requires job_function<Function, Data>
    task_handle continue_with(job_label label, Data data, Function function) const
    {
        return continue_task(std::move(label),
                             detail::bind_job(std::move(data), std::move(function)));
    }

    /// @brief Attach a child or return a handle with a synchronous rejection.
    template <context_function Function>
    [[nodiscard]] task_handle try_spawn(job_label label, Function function) const
    {
        return submit_child(std::move(label), detail::bind_context(std::move(function)));
    }

    /// @brief Retain explicit input only for successfully admitted work.
    template <typename Data, typename Function>
        requires job_function<Function, Data>
    [[nodiscard]] task_handle try_spawn(job_label label, Data data, Function function) const
    {
        return submit_child(std::move(label),
                            detail::bind_job(std::move(data), std::move(function)));
    }

    /// @brief Attach a child to the currently executing scope; parent completion joins it before
    /// releasing input.
    ///
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <context_function Function> task_handle spawn(job_label label, Function function) const
    {
        return submit(std::move(label), detail::bind_context(std::move(function)), {});
    }

    /// @brief Attach a child gated by successful prerequisites; the current parent joins it.
    /// Failed prerequisites suppress the child body.
    ///
    /// @param prerequisite Earlier task that must complete successfully before this body may run.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <context_function Function>
    task_handle after(const task_handle& prerequisite, job_label label, Function function) const
    {
        return after(std::span{&prerequisite, 1}, std::move(label), std::move(function));
    }

    /// @brief Attach a child gated by successful prerequisites; the current parent joins it.
    /// Failed prerequisites suppress the child body.
    ///
    /// @param prerequisites Earlier tasks whose successful completion makes this body eligible.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <context_function Function>
    task_handle after(std::span<const task_handle> prerequisites, job_label label,
                      Function function) const
    {
        return submit_child(std::move(label), detail::bind_context(std::move(function)),
                            prerequisites);
    }

    /// @brief Attach a child gated by successful prerequisites; the current parent joins it.
    /// Failed prerequisites suppress the child body.
    ///
    /// @param prerequisites Earlier tasks whose successful completion makes this body eligible.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <context_function Function>
    task_handle after(std::initializer_list<task_handle> prerequisites, job_label label,
                      Function function) const
    {
        return after(std::span{prerequisites.begin(), prerequisites.size()}, std::move(label),
                     std::move(function));
    }

    /// @brief Attach a child to the currently executing scope; parent completion joins it before
    /// releasing input.
    ///
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param data Input value retained by the newly submitted task and its attached descendants;
    /// borrowed targets must independently remain valid through that task completion.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <typename Data, typename Function>
        requires job_function<Function, Data>
    task_handle spawn(job_label label, Data data, Function function) const
    {
        return submit(std::move(label), detail::bind_job(std::move(data), std::move(function)), {});
    }

    /// @brief Attach a child gated by successful prerequisites; the current parent joins it.
    /// Failed prerequisites suppress the child body.
    ///
    /// @param prerequisite Earlier task that must complete successfully before this body may run.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param data Input value retained by the newly submitted task and its attached descendants;
    /// borrowed targets must independently remain valid through that task completion.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <typename Data, typename Function>
        requires job_function<Function, Data>
    task_handle after(const task_handle& prerequisite, job_label label, Data data,
                      Function function) const
    {
        return after(std::span{&prerequisite, 1}, std::move(label), std::move(data),
                     std::move(function));
    }

    /// @brief Attach a child gated by successful prerequisites; the current parent joins it.
    /// Failed prerequisites suppress the child body.
    ///
    /// @param prerequisites Earlier tasks whose successful completion makes this body eligible.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param data Input value retained by the newly submitted task and its attached descendants;
    /// borrowed targets must independently remain valid through that task completion.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <typename Data, typename Function>
        requires job_function<Function, Data>
    task_handle after(std::span<const task_handle> prerequisites, job_label label, Data data,
                      Function function) const
    {
        return submit_child(std::move(label),
                            detail::bind_job(std::move(data), std::move(function)), prerequisites);
    }

    /// @brief Attach a child gated by successful prerequisites; the current parent joins it.
    /// Failed prerequisites suppress the child body.
    ///
    /// @param prerequisites Earlier tasks whose successful completion makes this body eligible.
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param data Input value retained by the newly submitted task and its attached descendants;
    /// borrowed targets must independently remain valid through that task completion.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <typename Data, typename Function>
        requires job_function<Function, Data>
    task_handle after(std::initializer_list<task_handle> prerequisites, job_label label, Data data,
                      Function function) const
    {
        return after(std::span{prerequisites.begin(), prerequisites.size()}, std::move(label),
                     std::move(data), std::move(function));
    }

    /// @brief Split a borrowed span into disjoint grains and return a handle joining every admitted
    /// chunk.
    ///
    /// Inspect admission() for a rejected root. Later chunk rejection fails
    /// the returned scope after accepted chunks join. Partial writes remain visible.
    ///
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param values Borrowed range; keep its elements alive until the returned handle joins all
    /// chunks.
    /// @param grain Positive maximum elements per dispatched chunk.
    /// @param function Capture-free callback invoked with an executor-created context.
    template <typename T, typename Function>
        requires job_function<Function, std::span<T>>
    task_handle parallel_for(job_label label, std::span<T> values, std::size_t grain,
                             Function function) const;

    /// @brief Attach a range scope using an explicit grain and execution policy.
    /// @param label Owned diagnostic scope name.
    /// @param values Borrowed input retained by the caller through all descendant joins.
    /// @param policy Positive maximum callback size and explicit execution mode.
    /// @param function Capture-free callback invoked on a worker with declared chunk access.
    template <typename T, typename Function>
        requires job_function<Function, std::span<T>>
    task_handle parallel_for(job_label label, std::span<T> values, range_policy policy,
                             Function function) const;

    /// @brief Check child admission and join a bounded set of disjoint chunks.
    template <typename T, typename Function>
        requires job_function<Function, std::span<T>>
    [[nodiscard]] task_handle try_parallel_for(job_label label, std::span<T> values,
                                               range_policy policy, Function function) const
    {
        return attach_range(std::move(label), values, policy, std::move(function), true);
    }

    /// @brief Select chunked execution with a positive grain and checked admission.
    template <typename T, typename Function>
        requires job_function<Function, std::span<T>>
    [[nodiscard]] task_handle try_parallel_for(job_label label, std::span<T> values,
                                               std::size_t grain, Function function) const
    {
        return try_parallel_for(std::move(label), values, range_policy{grain}, std::move(function));
    }

  private:
    friend struct detail::scheduler;
    /// @brief Create identical attached payloads for checked and legacy callers.
    template <typename T, typename Function>
        requires job_function<Function, std::span<T>>
    task_handle attach_range(job_label label, std::span<T> values, range_policy policy,
                             Function function, bool checked) const;
    friend struct detail::range_access;
    /// @brief Bind an executor-created context to its runtime and currently executing parent scope.
    job_context(std::weak_ptr<detail::scheduler> scheduler,
                std::weak_ptr<detail::task_state> parent);
    /// @brief Validate that this executor-created context is used by its still-executing callback.
    std::shared_ptr<detail::task_state> active_task() const;

    /// @brief Borrow a task only during its originating callback.
    detail::task_state* current() const noexcept;
    /// @brief Submit a separate continuation gated on the active scope's terminal publication.
    ///
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param body Owned continuation callable.
    task_handle continue_task(job_label label, detail::task_body body) const;
    /// @brief Admit an attached child with optional prerequisites while the current parent body is
    /// executing.
    ///
    /// @param label Owned diagnostic name and optional category for this work.
    /// @param body Owned child callable.
    /// @param prerequisites Earlier tasks whose successful completion makes this body eligible.
    task_handle submit(job_label label, detail::task_body body,
                       std::span<const task_handle> prerequisites) const;
    /// @brief Reject a stale parent before charging its budget.
    task_handle submit_child(job_label label, detail::task_body body,
                             std::span<const task_handle> prerequisites = {}) const;
    /// @brief Weak reference to the shared runtime; this client never creates a worker pool.
    std::weak_ptr<detail::scheduler> scheduler_;
    /// @brief Weak reference to the executing parent scope; it must not be reused after body
    /// return.
    std::weak_ptr<detail::task_state> parent_;
};
} // namespace atlas::jobs

#include <atlas/jobs/detail/range_jobs.hpp>
