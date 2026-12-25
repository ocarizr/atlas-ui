/** @file @brief One-shot notification and coordinator-only waiting for accepted reads. */
#include "streamer_state.hpp"
#include <atlas/jobs/execution.hpp>

namespace atlas::streaming
{
namespace
{
/// @brief Protect the storage owner from a recursive wait inside a notification.
void notify_read(std::function<void(read_outcome)> observer, read_outcome outcome) noexcept
{
    const jobs::nonblocking_scope scope;
    observer(outcome);
    observer = {};
}
} // namespace

/// @brief Synchronize with outcome and callback effects through the completion signal.
bool read_ticket::ready() const
{
    return refusal_ || (state_ && state_->ready.load(std::memory_order_acquire));
}

/// @brief Copy the bounded immutable outcome without consuming the ticket.
std::optional<read_outcome> read_ticket::poll() const
{
    if (refusal_)
    {
        return read_outcome{delivery_status::not_admitted, {}, {}, refusal_};
    }

    return ready() ? std::optional{state_->outcome} : std::nullopt;
}

/// @brief Reject all blocking observations on job threads, even on a completed ticket.
read_outcome read_ticket::wait() const
{
    if (!jobs::is_coordinator_thread())
    {
        return {delivery_status::wrong_thread};
    }

    if (refusal_)
    {
        return {delivery_status::not_admitted, {}, {}, refusal_};
    }

    if (!state_)
    {
        return {};
    }

    std::unique_lock lock{state_->mutex};
    state_->finished.wait(lock,
                          [this]
                          {
                              return ready();
                          });
    return state_->outcome;
}

/// @brief Limit the coordinator wait without changing notification or result ownership.
bool read_ticket::wait_for(std::chrono::milliseconds timeout) const
{
    if (!jobs::is_coordinator_thread())
    {
        return false;
    }

    if (!state_)
    {
        return refusal_.has_value();
    }

    std::unique_lock lock{state_->mutex};
    return state_->finished.wait_for(lock, timeout,
                                     [this]
                                     {
                                         return ready();
                                     });
}

/// @brief A rejected worker wait cannot consume the coordinator's observation.
read_outcome read_ticket::get()
{
    const auto outcome = wait();
    if (outcome.delivery != delivery_status::wrong_thread)
    {
        state_.reset();
        refusal_.reset();
    }

    return outcome;
}

/// @brief The lock arbitrates between registering before and observing after publication.
bool read_ticket::observe(std::function<void(read_outcome)> observer) const
{
    if (!state_ || !observer)
    {
        return false;
    }

    {
        const std::lock_guard lock{state_->mutex};
        if (state_->claimed)
        {
            return false;
        }

        state_->claimed = true;
        if (!ready())
        {
            state_->observer = std::move(observer);
            return true;
        }
    }

    notify_read(std::move(observer), state_->outcome);
    return true;
}

/// @brief Release the observer's captures before reporting a drained shutdown.
void detail::ticket_state::notify()
{
    std::function<void(read_outcome)> pending;
    {
        const std::lock_guard lock{mutex};
        pending = std::move(observer);
    }

    if (pending)
    {
        notify_read(std::move(pending), outcome);
    }
}
} // namespace atlas::streaming
