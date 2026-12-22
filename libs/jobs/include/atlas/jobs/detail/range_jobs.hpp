/**
 * @file
 * @brief Disjoint borrowed range chunks with explicit input lifetime and scoped joins.
 */

#pragma once

namespace atlas::jobs::detail
{
/// @brief One disjoint borrowed span chunk and its copied capture-free range function.
template <typename T, typename Function> struct range_chunk
{
    /// @brief Metric/workload storage owned by this scope or borrowed span input where specified.
    std::span<T> values;
    /// @brief Capture-free callable retained with its explicit payload.
    Function function;
};

/// @brief Execute one borrowed range chunk with its declared access guard held.
///
/// @param context Executor-provided access and cancellation capabilities.
/// @param payload Borrowed chunk and copied range callable.
template <typename T, typename Function>
job_result run_chunk(job_context& context, range_chunk<T, Function>& payload)
{
    const auto region = [&]
    {
        if constexpr (std::is_const_v<T>)
        {
            return read_access(payload.values);
        }
        else
        {
            return write_access(payload.values);
        }
    }();
    auto guard = context.access(region);
    return invoke_job(payload.function, context, payload.values);
}

/// @brief Owned range-dispatch metadata retained until all chunks join.
template <typename T, typename Function> struct range_payload
{
    /// @brief Metric/workload storage owned by this scope or borrowed span input where specified.
    std::span<T> values;
    /// @brief Caller-selected number of elements per dispatched range chunk.
    range_policy policy;
    /// @brief Capture-free callable retained with its explicit payload.
    Function function;
};

/// @brief Validate span/grain inputs and join all admitted chunks, preserving the small-range path.
///
/// @param context Executor-provided child-dispatch and cancellation capabilities.
/// @param payload Borrowed range, chunk size and copied range callable.
template <typename T, typename Function>
job_result run_ranges(job_context& context, range_payload<T, Function>& payload)
{
    context.throw_if_cancelled();
    if (payload.values.empty())
    {
        return job_result::success();
    }

    if (payload.values.size() <= payload.policy.grain)
    {
        range_chunk<T, Function> chunk{payload.values, payload.function};
        return run_chunk(context, chunk);
    }

    if (payload.policy.execution == range_execution::single_task)
    {
        for (std::size_t start = 0; start < payload.values.size();)
        {
            context.throw_if_cancelled();
            const auto count = std::min(payload.policy.grain, payload.values.size() - start);
            range_chunk<T, Function> chunk{payload.values.subspan(start, count), payload.function};
            auto result = run_chunk(context, chunk);
            if (!result.has_value())
            {
                return result;
            }

            start += count;
        }

        return job_result::success();
    }

    const auto label = range_access::label(context);
    std::array<ready_task, ready_batch_capacity> requests;
    std::size_t prepared = 0;
    try
    {
        for (std::size_t start = 0; start < payload.values.size();)
        {
            context.throw_if_cancelled();
            const auto count = std::min(payload.policy.grain, payload.values.size() - start);
            range_chunk<T, Function> chunk{payload.values.subspan(start, count), payload.function};
            requests[prepared] = {
                job_label{std::string{label.first} + " [" + std::to_string(start) + "]",
                          std::string{label.second}},
                bind_job(std::move(chunk), &run_chunk<T, Function>)};
            ++prepared;
            start += count;
            if (prepared == requests.size())
            {
                range_access::submit(context,
                                     std::span{requests}.first(std::exchange(prepared, 0)));
            }
        }
    }
    catch (...)
    {
        // A later label/callable failure cannot discard earlier buffered children.
        // Clear the count before publication: a failed partial admission must not retry them.
        if (prepared)
        {
            range_access::submit(context, std::span{requests}.first(std::exchange(prepared, 0)));
        }

        throw;
    }

    if (prepared)
    {
        range_access::submit(context, std::span{requests}.first(prepared));
    }

    return job_result::success();
}

/// @brief Reject invalid policies before scheduler admission, including for empty input.
inline void require_range_policy(range_policy policy)
{
    if (policy.grain == 0)
    {
        throw std::invalid_argument{"ParallelFor grain must be positive"};
    }

    if (policy.execution != range_execution::chunks &&
        policy.execution != range_execution::single_task)
    {
        throw std::invalid_argument{"ParallelFor execution policy is invalid"};
    }
}
} // namespace atlas::jobs::detail

namespace atlas::jobs
{
/// @brief Split a borrowed span into disjoint grains and return a handle joining every admitted
/// chunk.
///
/// Scope rejection throws job_capacity_exceeded at submission. Later chunk rejection fails
/// the returned scope with job_error after accepted chunks join; partial writes remain.
///
/// @param label Owned diagnostic name and optional category for this work.
/// @param values Borrowed range; keep its elements alive until the returned handle joins all
/// chunks.
/// @param grain Positive maximum elements per dispatched chunk.
/// @param function Capture-free callback invoked with an executor-created context.
template <typename T, typename Function>
    requires job_function<Function, std::span<T>>
task_handle job_dispatcher::parallel_for(job_label label, std::span<T> values, std::size_t grain,
                                         Function function) const
{
    return parallel_for(std::move(label), values, range_policy{grain}, std::move(function));
}

/// @brief Split a borrowed span into disjoint grains and return a handle joining every admitted
/// chunk.
///
/// Scope rejection throws job_capacity_exceeded at submission. Later chunk rejection fails
/// the returned scope with job_error after accepted chunks join; partial writes remain.
///
/// @param label Owned diagnostic name and optional category for this work.
/// @param values Borrowed range; keep its elements alive until the returned handle joins all
/// chunks.
/// @param grain Positive maximum elements per dispatched chunk.
/// @param function Capture-free callback invoked with an executor-created context.
template <typename T, typename Function>
    requires job_function<Function, std::span<T>>
task_handle job_context::parallel_for(job_label label, std::span<T> values, std::size_t grain,
                                      Function function) const
{
    return parallel_for(std::move(label), values, range_policy{grain}, std::move(function));
}

/// @brief Validate policy and asynchronously submit a joining range root.
template <typename T, typename Function>
    requires job_function<Function, std::span<T>>
task_handle job_dispatcher::parallel_for(job_label label, std::span<T> values, range_policy policy,
                                         Function function) const
{
    detail::require_range_policy(policy);
    detail::range_payload<T, Function> payload{values, policy, std::move(function)};
    detail::require_function(payload.function);
    return submit(std::move(label),
                  detail::bind_job(std::move(payload), &detail::run_ranges<T, Function>), {});
}

/// @brief Validate policy and attach a joining range scope to the executing parent.
template <typename T, typename Function>
    requires job_function<Function, std::span<T>>
task_handle job_context::parallel_for(job_label label, std::span<T> values, range_policy policy,
                                      Function function) const
{
    detail::require_range_policy(policy);
    detail::range_payload<T, Function> payload{values, policy, std::move(function)};
    detail::require_function(payload.function);
    return submit(std::move(label),
                  detail::bind_job(std::move(payload), &detail::run_ranges<T, Function>), {});
}
} // namespace atlas::jobs
