/** @file @brief Stack-owned targeted coordinator waits with protected intrusive registration. */
#pragma once
#include "callback_mailbox.hpp"
#include "scheduler_profile.hpp"
#include <optional>

namespace atlas::jobs::detail
{
/// @brief One pending task wait; registration and signals share the scheduler's mutex.
class coordinator_waiter
{
  public:
    /// @brief Construct before taking the pool lock; only intrusive profiling needs an auxiliary
    /// CV.
    explicit coordinator_waiter(scheduler_profile* profile) : profile_{profile}
    {
        if (profile_)
        {
            measured_.emplace();
        }
    }

    /// @brief Unique stack identity cannot be transferred while registered.
    coordinator_waiter(const coordinator_waiter&) = delete;
    /// @brief Unique stack identity cannot be reassigned while registered.
    coordinator_waiter& operator=(const coordinator_waiter&) = delete;

    /// @brief Scoped registration detaches before the wait releases the scheduler mutex.
    class registration
    {
      public:
        /// @brief Link into the task's wait set and origin mailbox under the pool lock.
        registration(coordinator_waiter& waiter, coordinator_waiter*& head,
                     callback_mailbox* mailbox, std::size_t& count)
            : waiter_{waiter}, head_{head}, mailbox_{mailbox}, count_{count}
        {
            waiter_.next_ = head_;
            if (head_)
            {
                head_->previous_ = &waiter_;
            }

            head_ = &waiter_;
            if (mailbox_)
            {
                mailbox_->waiting = &waiter_;
            }

            ++count_;
        }

        /// @brief Unlink even when a condition wait throws; the pool lock is still held.
        ~registration()
        {
            if (waiter_.previous_)
            {
                waiter_.previous_->next_ = waiter_.next_;
            }
            else
            {
                head_ = waiter_.next_;
            }

            if (waiter_.next_)
            {
                waiter_.next_->previous_ = waiter_.previous_;
            }

            if (mailbox_)
            {
                mailbox_->waiting = nullptr;
            }

            waiter_.previous_ = waiter_.next_ = nullptr;
            --count_;
        }

        registration(const registration&) = delete; ///< Each registration unlinks exactly once.
        registration& operator=(const registration&) = delete; ///< No ownership reassignment.

      private:
        coordinator_waiter& waiter_; ///< Stack waiter outlives this registration.
        coordinator_waiter*& head_;  ///< Task ownership is retained across callback pumping.
        callback_mailbox* mailbox_;  ///< Origin mailbox retained by the wait operation.
        std::size_t& count_;         ///< Protected total for diagnostics and lifecycle tests.
    };

    /// @brief Park until the protected task/mailbox predicate becomes true.
    template <typename Predicate>
    void wait(std::unique_lock<scheduler_mutex>& lock, Predicate predicate)
    {
        if (measured_)
        {
            measured_->wait(lock, predicate);
        }
        else
        {
            while (!predicate())
            {
                lock.mutex()->wait_unprofiled(condition_);
            }
        }
    }

    /// @brief Signal one registered thread without scanning unrelated tasks or producers.
    void notify()
    {
        if (measured_)
        {
            profile_->coordinator_notify_one.fetch_add(1, std::memory_order_relaxed);
            measured_->notify_one();
        }
        else
        {
            condition_.notify_one();
        }
    }

    /// @brief Walk only the wait set of the task currently being completed.
    coordinator_waiter* next() const noexcept
    {
        return next_;
    }

  private:
    scheduler_profile* profile_;        ///< Optional intrusive diagnostic storage.
    std::condition_variable condition_; ///< Allocation-free native condition for ordinary waits.
    std::optional<std::condition_variable_any> measured_; ///< Preserve profiled reacquisition data.
    coordinator_waiter* previous_{nullptr};               ///< Protected intrusive predecessor.
    coordinator_waiter* next_{nullptr};                   ///< Protected intrusive successor.
};
} // namespace atlas::jobs::detail
