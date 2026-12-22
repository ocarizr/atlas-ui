/**
 * @file
 * @brief Shared worker-pool lifecycle, coordinator waits and aggregate observation.
 */

#include <atlas/jobs/job_system.hpp>

#include "execution_context.hpp"
#include "scheduler_state.hpp"

#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

namespace atlas::jobs
{
namespace
{
/// @brief Borrow a selected cause only during translation for a legacy waiter.
struct named_failure
{
    const std::string& name;        ///< Original graph node or independent job label.
    const detail::job_cause& error; ///< Selected immutable cause.
};

/// @brief Preserve the old throwing interface at the coordinator boundary.
[[noreturn]] void raise_failure(named_failure node);
} // namespace

/// @brief Observe fixed diagnostic counters without acquiring the measured scheduler mutex.
scheduler_profile_report job_system::profile_report() const
{
    return impl_->profile ? impl_->profile->snapshot() : scheduler_profile_report{};
}

/// @brief Create an empty legacy handle or retain its shared completion and weak runtime identity.
job_handle::job_handle(std::shared_future<void> completion, std::weak_ptr<const void> owner)
    : completion_{std::move(completion)}, owner_{std::move(owner)}
{
}

/// @brief Retire old result members together, after their reservation has moved to the temporary.
job_handle& job_handle::operator=(job_handle other) noexcept
{
    admission_.swap(other.admission_);
    cause_.swap(other.cause_);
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
    try
    {
        shutdown();
    }
    catch (...)
    {
        std::terminate();
    }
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
    if (!job)
    {
        throw std::invalid_argument{"Cannot submit an empty job"};
    }

    auto reservation = impl_->admission->reserve(1);
    detail::ready_queue prepared;
    auto& task = prepared.emplace_back();
    task.callback = std::move(job);
    task.admission = reservation;
    task.completion.emplace();
    auto completion = task.completion->get_future().share();
    auto cause = std::make_shared<detail::job_cause>();
    task.independent = cause;
    {
        const std::lock_guard lock{impl_->mutex};
        if (!impl_->accepting)
        {
            throw std::logic_error{"The job system is shutting down"};
        }

        task.index = impl_->submitted;
        impl_->queue.push(prepared, job_priority::normal);
        ++impl_->submitted;
        impl_->notify_ready(1);
    }
    job_handle result{std::move(completion), impl_->identity};
    result.cause_ = std::move(cause);
    result.admission_ = std::move(reservation);
    return result;
}

/// @brief Validate and snapshot the entire DAG before publishing any callback.
graph_handle job_system::submit_graph(const job_graph& graph)
{
    // All callback copies, nodes and queue links are allocated before publication.
    auto reservation =
        impl_->admission->reserve(impl_->admission->limit ? graph.admission_records() : 0);
    auto state = graph.snapshot();
    state->admission = std::move(reservation);
    {
        const std::lock_guard lock{impl_->mutex};
        if (!impl_->accepting)
        {
            throw std::logic_error{"The job system is shutting down"};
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
    return graph_handle{std::move(state)};
}

/// @brief Wait only from a coordinator, publish task effects and rethrow the recorded failure.
void job_system::wait(const job_handle& job) const
{
    detail::require_coordinator();
    if (!job.completion_.valid() || job.owner_.lock() != impl_->identity)
    {
        throw std::invalid_argument{"Invalid handle or handle owned by another job system"};
    }

    job.completion_.get();
    if (*job.cause_)
    {
        raise_failure({"independent job", *job.cause_});
    }
}

/// @brief Waiting on the legacy signal without get preserves even thrown failures as data.
job_result job_system::wait_result(const job_handle& job) const
{
    detail::require_coordinator();
    if (!job.completion_.valid() || job.owner_.lock() != impl_->identity)
    {
        return job_result::failure(job_failure{job_errc::invalid_handle});
    }

    job.completion_.wait();
    return job.cause_->result();
}

/// @brief Wait for accepted work and observer delivery to drain; concurrent producers may submit
/// afterward.
void job_system::wait_idle() const
{
    detail::require_coordinator();
    impl_->wait_for_idle();
}

/// @brief Wait only from a coordinator, publish task effects and rethrow the recorded failure.
void job_system::wait(const graph_handle& graph) const
{
    detail::require_coordinator();
    if (!graph.state_ || graph.state_->scheduler.lock() != impl_->identity)
    {
        throw std::invalid_argument{"Invalid graph handle or handle owned by another job system"};
    }

    graph.state_->finished.wait(false, std::memory_order_acquire);
    if (const auto& failure = graph.state_->failure)
    {
        const auto& node = graph.state_->nodes[failure->origin - 1];
        raise_failure({node.name, node.error});
    }
}

namespace
{
/// @brief Translate the immutable record for throwing coordinators.
[[noreturn]] void raise_failure(named_failure node)
{
    throw graph_error{node.name, node.error};
}
} // namespace

/// @brief Repeated aggregate observations select the same cause regardless of arrival order.
job_result job_system::wait_result(const graph_handle& graph) const
{
    detail::require_coordinator();
    if (!graph.state_ || graph.state_->scheduler.lock() != impl_->identity)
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
    return impl_->dispatch_callbacks(limit);
}

/// @brief Stop accepting new roots, drain accepted work and join owned workers; never call from a
/// job.
void job_system::shutdown()
{
    detail::require_coordinator();
    impl_->drain_and_stop();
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
