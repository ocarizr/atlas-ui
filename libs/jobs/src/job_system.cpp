/**
 * @file
 * @brief Shared worker-pool lifecycle, coordinator waits and aggregate observation.
 */

#include <atlas/jobs/execution.hpp>
#include <atlas/jobs/job_system.hpp>

#include "execution_context.hpp"
#include "scheduler_state.hpp"

#include <condition_variable>
#include <mutex>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

namespace atlas::jobs
{
/// @brief Observe fixed diagnostic counters without acquiring the measured scheduler mutex.
scheduler_profile_report job_system::profile_report() const
{
    return impl_->profile ? impl_->profile->snapshot() : scheduler_profile_report{};
}

/// @brief Acquire publication before reading the immutable worker result.
job_result job_handle::outcome() const noexcept
{
    if (!completion_)
    {
        return admission();
    }

    if (!completion_->ready.load(std::memory_order_acquire))
    {
        return job_result::failure(job_failure{job_errc::not_ready});
    }

    const auto& failure = completion_->failure;
    return failure ? job_result::failure(*failure) : job_result::success();
}

/// @brief Retire old result members together, after their reservation has moved to the temporary.
job_handle& job_handle::operator=(job_handle other) noexcept
{
    std::swap(rejection_, other.rejection_);
    std::swap(completion_, other.completion_);
    owner_.swap(other.owner_);
    return *this;
}

/// @brief Create the configured persistent pool; invalid worker counts/options are rejected before
/// use.
job_system::job_system(std::size_t worker_count, job_sanitizer_options sanitizer)
    : job_system{job_system_options{worker_count, sanitizer, {}, 0, {}}}
{
}

/// @brief Create the configured persistent pool; invalid worker counts/options are rejected before
/// use.
job_system::job_system(job_system_options options)
    : impl_{std::make_shared<detail::scheduler>(std::move(options))}
{
}

/// @brief Invalid configuration is permanent and independent of the shutdown state.
job_result job_system::initialization() const noexcept
{
    return impl_->initialization_error
               ? job_result::failure(job_failure{*impl_->initialization_error})
               : job_result::success();
}

/// @brief Copy the bounded incremental-task trace; pending or dropped entries indicate an
/// incomplete capture.
job_trace_report job_system::trace_report() const
{
    const std::lock_guard lock{impl_->mutex};
    return {impl_->trace_capacity != 0,
            impl_->worker_count,
            impl_->trace_dropped,
            impl_->trace_admitted - impl_->trace_records.size(),
            impl_->trace_records,
            impl_->runtime_id,
            impl_->epoch,
            impl_->trace_records.capacity() * sizeof(task_trace)};
}

/// @brief Drain accepted work and release persistent resources; callers must obey the enclosing
/// coordinator/lifetime contract.
job_system::~job_system()
{
    (void)try_shutdown();
}

/// @brief Return a non-owning client of the existing pool without creating worker threads.
job_dispatcher job_system::dispatcher() const
{
    return job_dispatcher{impl_};
}

/// @brief Copy bounded declared-access diagnostics, including dropped-report counts.
job_sanitizer_report job_system::sanitizer_report() const
{
    return impl_->sanitizer->report();
}

/// @brief Admit a legacy independent callback and retain its completion result for coordinator
/// observation.
job_handle job_system::submit(job_callback job)
{
    if (impl_->initialization_error)
    {
        return job_handle{*impl_->initialization_error};
    }

    if (!job)
    {
        return job_handle{job_errc::invalid_callback};
    }

    auto reservation = impl_->admission->reserve(1);
    if (!reservation)
    {
        return job_handle{job_errc::capacity_exceeded};
    }

    detail::ready_queue prepared;
    auto* task = prepared.emplace_back();
    if (!task)
    {
        return job_handle{job_errc::storage_exhausted};
    }

    job_handle result;
    result.completion_ = std::make_shared<detail::independent_state>();
    result.completion_->admission = std::move(*reservation);
    result.owner_ = impl_->identity;
    task->independent = result.completion_;
    task->callback = std::move(job);
    {
        const std::lock_guard lock{impl_->mutex};
        if (!impl_->accepting)
        {
            return job_handle{job_errc::stopped};
        }

        task->index = impl_->submitted;
        impl_->queue.push(prepared, job_priority::normal);
        ++impl_->submitted;
        impl_->notify_ready(1);
    }
    return result;
}

/// @brief Validate and snapshot the entire DAG before publishing any callback.
graph_handle job_system::submit_graph(const job_graph& graph)
{
    if (impl_->initialization_error)
    {
        return graph_handle{job_failure{*impl_->initialization_error}};
    }

    const auto records = graph.admission_records();
    if (const auto* error = records.error_if())
    {
        return graph_handle{*error};
    }

    auto reservation = impl_->admission->reserve(*records.value_if());
    if (!reservation)
    {
        return graph_handle{job_failure{job_errc::capacity_exceeded}};
    }

    auto execution = graph.snapshot();
    auto& state = execution.state_;
    if (!state)
    {
        return execution;
    }

    state->admission = std::move(*reservation);
    {
        const std::lock_guard lock{impl_->mutex};
        if (!impl_->accepting)
        {
            return graph_handle{job_failure{job_errc::stopped}};
        }

        state->scheduler = impl_->identity;
        const auto roots = state->publish(state, impl_->queue.normal());
        impl_->submitted += state->nodes.size();
        impl_->waiting += state->nodes.size() - roots;
        impl_->notify_ready(roots);
        if (state->nodes.empty())
        {
            state->finished.store(true, std::memory_order_release);
        }
    }
    return execution;
}

/// @brief Wait for independent callback cleanup without observing pending input storage.
job_result job_system::wait_result(const job_handle& job) const
{
    if (!is_coordinator_thread())
    {
        return job_result::failure(job_failure{job_errc::wrong_thread});
    }

    if (auto admission = job.admission(); !admission.has_value())
    {
        return admission;
    }

    if (job.owner_.lock() != impl_->identity)
    {
        return job_result::failure(job_failure{job_errc::invalid_handle});
    }

    job.completion_->ready.wait(false, std::memory_order_acquire);
    return job.outcome();
}

/// @brief Wait for accepted work and observer delivery to drain; concurrent producers may submit
/// afterward.
void job_system::wait_idle() const
{
    (void)try_wait_idle();
}

/// @brief Worker and observer refusal must precede draining a potentially dependent callback.
job_result job_system::try_wait_idle() const
{
    if (impl_->initialization_error)
    {
        return initialization();
    }

    if (!is_coordinator_thread())
    {
        return job_result::failure(job_failure{job_errc::wrong_thread});
    }

    impl_->wait_for_idle();
    return job_result::success();
}

/// @brief Repeated aggregate observations select the same cause regardless of arrival order.
job_result job_system::wait_result(const graph_handle& graph) const
{
    if (!is_coordinator_thread())
    {
        return job_result::failure(job_failure{job_errc::wrong_thread});
    }

    if (auto admission = graph.admission(); !admission.has_value())
    {
        return admission;
    }

    if (graph.state_->scheduler.lock() != impl_->identity)
    {
        return job_result::failure(job_failure{job_errc::invalid_handle});
    }

    graph.state_->finished.wait(false, std::memory_order_acquire);
    const auto& failure = graph.state_->failure;
    return failure ? job_result::failure(*failure) : job_result::success();
}

/// @brief Deliver up to the requested number of this coordinator's queued notifications.
std::size_t job_system::dispatch_callbacks(std::size_t limit)
{
    if (impl_->initialization_error || !is_coordinator_thread())
    {
        return 0;
    }

    return impl_->dispatch_callbacks(limit);
}

/// @brief Refuse forbidden callback pumping before touching any mailbox.
atlas::result<std::size_t, job_failure> job_system::try_dispatch_callbacks(std::size_t limit)
{
    /// @brief Return delivered callback count or a typed dispatch error.
    using dispatch_result = atlas::result<std::size_t, job_failure>;
    if (impl_->initialization_error)
    {
        return dispatch_result::failure(job_failure{*impl_->initialization_error});
    }

    if (!is_coordinator_thread())
    {
        return dispatch_result::failure(job_failure{job_errc::wrong_thread});
    }

    return dispatch_result::success(impl_->dispatch_callbacks(limit));
}

/// @brief Stop accepting new roots, drain accepted work and join owned workers; never call from a
/// job.
void job_system::shutdown()
{
    (void)try_shutdown();
}

/// @brief Check the caller before mutating admission or joining owned workers.
job_result job_system::try_shutdown()
{
    if (impl_->initialization_error)
    {
        return initialization();
    }

    if (!is_coordinator_thread())
    {
        return job_result::failure(job_failure{job_errc::wrong_thread});
    }

    impl_->drain_and_stop();
    return job_result::success();
}

/// @brief Return an observational snapshot of this instance's counters without resetting them.
job_statistics job_system::statistics() const
{
    const std::lock_guard lock{impl_->mutex};
    auto sizes = impl_->queue.sizes();
    for (std::size_t index = 0; index < sizes.size(); ++index)
    {
        sizes[index] += impl_->affine_queued[index];
    }

    return {impl_->worker_count,
            sizes[0] + sizes[1] + sizes[2],
            impl_->running,
            impl_->submitted,
            impl_->completed,
            impl_->waiting,
            impl_->failed,
            impl_->skipped,
            impl_->callbacks_dispatched,
            impl_->caller_dispatched,
            impl_->cancelled,
            sizes,
            impl_->queue.dispatched,
            impl_->admission->limit,
            impl_->admission->used.load(std::memory_order_relaxed),
            impl_->admission->peak.load(std::memory_order_relaxed),
            impl_->admission->rejected.load(std::memory_order_relaxed)};
}
} // namespace atlas::jobs
