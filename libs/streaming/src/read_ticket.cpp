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
    return state_ && state_->finished.wait_for(std::chrono::milliseconds::zero()) ==
                         std::future_status::ready;
}

/// @brief Copy the bounded immutable outcome without consuming the ticket.
std::optional<read_outcome> read_ticket::poll() const
{
    return ready() ? std::optional{state_->outcome} : std::nullopt;
}

/// @brief Reject all blocking observations on job threads, even on a completed ticket.
read_outcome read_ticket::wait() const
{
    jobs::require_coordinator_thread();
    if (!state_)
    {
        return {};
    }

    state_->finished.wait();
    return state_->outcome;
}

/// @brief Limit the coordinator wait without changing notification or result ownership.
bool read_ticket::wait_for(std::chrono::milliseconds timeout) const
{
    jobs::require_coordinator_thread();
    return state_ && state_->finished.wait_for(timeout) == std::future_status::ready;
}

/// @brief Transfer before checking the legacy cause, including on a throwing completion.
read_outcome read_ticket::get()
{
    jobs::require_coordinator_thread();
    if (!state_)
    {
        return {};
    }

    auto signal = std::move(state_);
    signal->finished.get();
    return signal->outcome;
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
