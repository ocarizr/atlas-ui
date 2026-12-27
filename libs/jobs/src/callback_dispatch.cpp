/**
 * @file
 * @brief Coordinator/worker-affine notification dispatch and cooperative waiting.
 */

#include "callback_mailbox.hpp"
#include "coordinator_waiter.hpp"
#include "execution_context.hpp"
#include "scheduler_state.hpp"

namespace atlas::jobs::detail
{
namespace
{
/// @brief Retire drain registration under the pool lock, including exceptional condition returns.
struct idle_registration
{
    scheduler& runtime;        ///< Protected pool accounting outlives this wait.
    callback_mailbox* mailbox; ///< Optional origin retained by the enclosing wait operation.

    /// @brief Register the drain predicate before atomically releasing the pool mutex.
    idle_registration(scheduler& pool, callback_mailbox* origin) : runtime{pool}, mailbox{origin}
    {
        ++runtime.progress_waiters;
        ++runtime.idle_waiters;
        if (mailbox)
        {
            mailbox->idle_waiting = true;
        }
    }

    /// @brief Remove the registration before its enclosing lock is released.
    ~idle_registration()
    {
        --runtime.progress_waiters;
        --runtime.idle_waiters;
        if (mailbox)
        {
            mailbox->idle_waiting = false;
        }
    }

    idle_registration(const idle_registration&) = delete; ///< Unique registration ownership.
    idle_registration& operator=(const idle_registration&) = delete; ///< No reassignment.
};
} // namespace

/// @brief Check the pool's idle predicate while its scheduler state is protected.
bool scheduler::is_idle() const
{
    return queue.empty() && affine_queued == std::array<std::size_t, 3>{} && running == 0 &&
           waiting == 0 && observing == 0 && retiring == 0;
}

/// @brief Select weighted ready work, preserving affine notifications and fixed-worker ownership.
bool scheduler::take_work(ready_queue& work, std::size_t worker_index)
{
    const scheduler_profile_scope measurement{profile.get(), scheduler_metric::queue_selection};
    auto& local = worker_mailboxes[worker_index]->ready;
    if (!local.empty() && (queue.empty() || callback_turn[worker_index]))
    {
        if (!local.try_take(work))
        {
            return false;
        }

        const auto group = static_cast<std::size_t>(work.front().task->options.priority);
        --affine_queued[group];
        ++callbacks_dispatched[group];
        callback_turn[worker_index] = 0;
    }
    else
    {
        if (!queue.try_take(work))
        {
            return false;
        }

        callback_turn[worker_index] = 1;
    }

    ++running;
    retiring += admission->limit ? 1U : 0U;
    const auto& entry = work.front();
    if (entry.graph)
    {
        const std::lock_guard graph_lock{entry.graph->mutex};
        entry.graph->nodes[entry.index].status = job_status::running;
    }

    if (entry.task)
    {
        start_task(*entry.task, worker_index);
    }

    return true;
}

/// @brief Take and execute one eligible caller-affine notification outside the scheduler lock.
bool scheduler::dispatch_one(const std::shared_ptr<callback_mailbox>& mailbox)
{
    if (!mailbox)
    {
        return false;
    }

    auto& work = mailbox->executing;
    {
        const std::lock_guard lock{mutex};
        if (mailbox->ready.empty())
        {
            return false;
        }

        if (!mailbox->ready.try_take(work))
        {
            return false;
        }

        const auto& task = work.front().task;
        --affine_queued[static_cast<std::size_t>(task->options.priority)];
        ++running;
        retiring += admission->limit ? 1U : 0U;
        ++caller_dispatched;
        ++callbacks_dispatched[static_cast<std::size_t>(task->options.priority)];
        start_task(*task, std::numeric_limits<std::size_t>::max(), true);
    }
    execute_task(work.front().task);
    work.clear();
    if (admission->limit)
    {
        const std::lock_guard lock{mutex};
        --retiring;
        notify_progress();
    }

    return true;
}

/// @brief Deliver up to the requested number of this coordinator's queued notifications.
std::size_t scheduler::dispatch_callbacks(std::size_t limit)
{
    const auto mailbox = current_mailbox(false);
    std::size_t delivered = 0;
    while (delivered < limit && dispatch_one(mailbox))
    {
        ++delivered;
    }

    return delivered;
}

/// @brief Cooperatively pump the caller's mailbox until the requested task becomes terminal.
void scheduler::wait_for(const std::shared_ptr<task_state>& task)
{
    const auto mailbox = current_mailbox(false);
    coordinator_waiter waiter{profile.get()};
    std::unique_lock lock{mutex};
    while (!terminal(task->status.load(std::memory_order_acquire)))
    {
        if (mailbox && !mailbox->ready.empty())
        {
            lock.unlock();
            dispatch_one(mailbox);
            lock.lock();
        }
        else
        {
            const coordinator_waiter::registration registration{waiter, task->completion_waiters,
                                                                mailbox.get(), progress_waiters};
            waiter.wait(lock,
                        [&]
                        {
                            return terminal(task->status.load()) ||
                                   (mailbox && !mailbox->ready.empty());
                        });
        }
    }
}

/// @brief Pump caller notifications while waiting for queues, running work and observers to drain.
void scheduler::wait_for_idle()
{
    const auto mailbox = current_mailbox(false);
    std::unique_lock lock{mutex};
    while (!is_idle())
    {
        if (mailbox && !mailbox->ready.empty())
        {
            lock.unlock();
            dispatch_one(mailbox);
            lock.lock();
        }
        else
        {
            const idle_registration registration{*this, mailbox.get()};
            progress.wait(lock,
                          [&]
                          {
                              return is_idle() || (mailbox && !mailbox->ready.empty());
                          });
        }
    }
}

/// @brief Completion addresses only waiters of this task; all registrations hold the pool mutex.
void scheduler::notify_task(task_state& task)
{
    for (auto* waiter = task.completion_waiters; waiter; waiter = waiter->next())
    {
        waiter->notify();
    }
}

/// @brief Affine publication satisfies the origin's mailbox predicate independently of pool idle.
void scheduler::notify_mailbox(callback_mailbox& mailbox)
{
    if (mailbox.waiting)
    {
        mailbox.waiting->notify();
    }
    else if (mailbox.idle_waiting)
    {
        if (profile)
        {
            profile->coordinator_notify_all.fetch_add(1, std::memory_order_relaxed);
        }

        progress.notify_all();
    }
}
} // namespace atlas::jobs::detail
