/**
 * @file
 * @brief Persistent worker creation, ready dispatch and draining lifecycle.
 */

#include "callback_mailbox.hpp"
#include "execution_context.hpp"
#include "scheduler_state.hpp"

#include <algorithm>
#include <bit>

namespace atlas::jobs::detail
{
/// @brief Signal only workers; count explicit calls rather than threads actually awakened.
void scheduler::notify_available(bool all)
{
    if (profile)
    {
        (all ? profile->notify_all : profile->notify_one).fetch_add(1, std::memory_order_relaxed);
    }

    if (all)
    {
        available.notify_all();
    }
    else
    {
        available.notify_one();
    }
}

/// @brief Limit shared-work signals to new entries and registered worker waits, under mutex.
void scheduler::notify_ready(std::size_t count)
{
    const auto notifications = std::min(count, parked_workers);
    for (std::size_t index = 0; index < notifications; ++index)
    {
        notify_available(false);
    }
}

/// @brief Under mutex, broadcast when registered drain waits can observe the idle predicate.
void scheduler::notify_progress()
{
    if (idle_waiters && is_idle())
    {
        if (profile)
        {
            profile->coordinator_notify_all.fetch_add(1, std::memory_order_relaxed);
        }

        progress.notify_all();
    }
}

namespace
{
/// @brief Distinguish combined captures without changing runtime-local task numbering.
std::atomic<std::uint64_t> next_runtime_id{1};

/// @brief Validate configuration before allocating any per-worker or trace storage.
std::optional<job_errc> configuration_error(const job_system_options& options) noexcept
{
    if (options.worker_count == 0)
    {
        return job_errc::invalid_worker_count;
    }

    if (!std::has_single_bit(options.sanitizer.cache_line_size))
    {
        return job_errc::invalid_sanitizer;
    }

    if (!options.scratch.block_size || !options.scratch.max_reserved_bytes ||
        !options.scratch.upstream)
    {
        return job_errc::invalid_scratch;
    }

    return std::nullopt;
}
} // namespace

/// @brief Initialize protected worker-pool state shared by direct dispatch, legacy graphs and
/// notification delivery.
scheduler::scheduler(job_system_options options)
    : initialization_error{configuration_error(options)},
      admission{std::make_shared<admission_budget>(options.max_admission_records)},
      profile{options.profile_scheduler ? std::make_unique<scheduler_profile>() : nullptr},
      runtime_id{next_runtime_id.fetch_add(1, std::memory_order_relaxed)},
      worker_count{initialization_error ? 0 : options.worker_count},
      scratch_config{options.scratch},
      trace_capacity{initialization_error ? 0 : options.trace_capacity},
      observer{std::move(options.observer)}, execution_threads(observer ? worker_count : 0),
      sanitizer{std::make_shared<access_registry>(options.sanitizer)}, mutex{profile.get()},
      worker_scratch(worker_count)
{
    const auto count = worker_count;
    if (initialization_error)
    {
        accepting = false;
        return;
    }

    workers.reserve(count);
    callback_turn.resize(count, 1);
    worker_mailboxes.reserve(count);
    for (std::size_t index = 0; index < count; ++index)
    {
        worker_mailboxes.push_back(std::make_shared<callback_mailbox>());
        worker_mailboxes.back()->worker_owned = true;
    }

    trace_records.reserve(trace_capacity);
    for (std::size_t index = 0; index < count; ++index)
    {
        workers.emplace_back(
            [this, index](const std::stop_token& stop)
            {
                run(stop, worker_scratch[index], index);
            });
    }
}

/// @brief Record execution-thread identity and callback start timing before running a body.
void scheduler::start_task(task_state& task, std::size_t worker_index, bool caller)
{
    task.worker_index = worker_index;
    if (task.notification)
    {
        task.notification->caller_thread = caller;
    }

    task.dispatch_index =
        (caller || (task.notification && !task.delivery_abandoned())) ? 0 : queue.dispatch_count;
    task.body_suppressed = !task.skipped && task.options.cancellation.stop_requested();
    task.started = task_clock::now();
    task.body_open = !task.skipped && !task.body_suppressed;
    task.status.store(task.body_open ? job_status::running : job_status::joining);
}

/// @brief Run one persistent worker's dispatch loop, parking only while no eligible work is
/// available.
void scheduler::run(const std::stop_token& stop, ready_queue& work, std::size_t worker_index)
{
    worker_thread = true;
    current_scheduler = this;
    current_worker_index = worker_index;
    if (observer)
    {
        execution_threads[worker_index] = std::this_thread::get_id();
    }

    const auto& mailbox = worker_mailboxes[worker_index];
    while (true)
    {
        {
            std::unique_lock lock{mutex};
            bool eligible = !queue.empty() || !mailbox->ready.empty();
            if (!eligible)
            {
                bool initial_check = true;
                auto previous_acquisition = mutex.acquisition_sequence();
                ++parked_workers;
                if (profile)
                {
                    profile->wait_calls.fetch_add(1, std::memory_order_relaxed);
                }

                eligible = available.wait(
                    lock, stop,
                    [&]
                    {
                        const bool eligible = !queue.empty() || !mailbox->ready.empty();
                        if (profile)
                        {
                            if (initial_check)
                            {
                                profile->parks.fetch_add(eligible ? 0U : 1U,
                                                         std::memory_order_relaxed);
                            }
                            else if (previous_acquisition != mutex.acquisition_sequence())
                            {
                                profile->wake_checks.fetch_add(1, std::memory_order_relaxed);
                                profile->empty_checks.fetch_add(eligible ? 0U : 1U,
                                                                std::memory_order_relaxed);
                            }
                        }

                        initial_check = false;
                        previous_acquisition = mutex.acquisition_sequence();
                        return eligible;
                    });
                --parked_workers;
            }

            if (!eligible)
            {
                break;
            }

            if (!take_work(work, worker_index))
            {
                continue;
            }
        }
        if (work.front().task)
        {
            execute_task(work.front().task);
        }
        else
        {
            std::optional<job_failure> outcome;
            const auto result = work.front().callback();
            if (const auto* failure = result.error_if())
            {
                outcome = *failure;
            }

            if (outcome)
            {
                outcome->origin = work.front().index + 1;
            }

            finish_legacy(work, outcome);
        }

        work.clear();
        if (admission->limit)
        {
            const std::lock_guard lock{mutex};
            --retiring;
            notify_progress();
        }
    }

    worker_thread = false;
    current_scheduler = nullptr;
}

/// @brief Publish graph and independent callback results after retiring input outside the lock.
void scheduler::finish_legacy(ready_queue& retired, const std::optional<job_failure>& outcome)
{
    // Retire independent input outside the scheduler lock, before waking observers.
    if (retired.front().independent)
    {
        retired.front().callback = {};
    }

    auto& work = retired.front();
    const std::lock_guard lock{mutex};
    --running;
    ++completed;
    if (outcome)
    {
        if (outcome->code == job_errc::cancelled)
        {
            ++cancelled;
        }
        else
        {
            ++failed;
        }
    }

    if (work.graph)
    {
        const auto ready_before = queue.size();
        const auto result = work.graph->finish(work.graph, work.index, outcome,
                                               {.ready = queue.normal(), .retired = retired});
        waiting -= result.released;
        completed += result.skipped;
        skipped += result.skipped;
        if (result.finished)
        {
            work.graph->finished.store(true, std::memory_order_release);
            work.graph->finished.notify_all();
        }

        notify_ready(queue.size() - ready_before);
    }
    else
    {
        work.independent->failure = outcome;
        work.independent->ready.store(true, std::memory_order_release);
        work.independent->ready.notify_all();
    }

    notify_progress();
}

/// @brief Serialize shutdown, drain accepted work and signal/join persistent workers.
void scheduler::drain_and_stop()
{
    {
        const std::lock_guard lock{mutex};
        accepting = false;
    }
    wait_for_idle();
    const std::lock_guard lifecycle_lock{lifecycle_mutex};
    workers.clear();
}
} // namespace atlas::jobs::detail
