/** @file @brief Recording policies and exact-once task publication. */
#include <atlas/renderer/recording.hpp>
#include <stdexcept>

namespace atlas::renderer
{
/// @brief Bound scheduling metadata independently of platform APIs.
void recording_options::validate() const
{
    if (min_draws_per_batch == 0 || max_batches == 0 || max_batches > 64)
    {
        throw std::invalid_argument("recording grain and batch count must be positive and bounded");
    }
}

/// @brief Publish success or the original failure with release ordering.
void recording_task::run()
{
    const auto status = try_run();
    if (status.has_value())
    {
        return;
    }

    if (*status.error_if() == recording_errc::already_started)
    {
        throw std::logic_error("recording task must execute exactly once");
    }

    verify();
}

/// @brief Capture native recording failures at the worker boundary.
recording_result recording_task::try_run() noexcept
{
    auto pending = phase::pending;
    if (!state_.compare_exchange_strong(pending, phase::running))
    {
        return recording_result::failure(recording_errc::already_started);
    }

    try
    {
        record();
        state_.store(phase::succeeded, std::memory_order_release);
        return recording_result::success();
    }
    catch (...)
    {
        failure_ = std::current_exception();
        state_.store(phase::failed, std::memory_order_release);
        return recording_result::failure(recording_errc::failed);
    }
}

/// @brief Acquire the terminal publication before observing recording results.
recording_result recording_task::outcome() const noexcept
{
    const auto state = state_.load(std::memory_order_acquire);
    if (state == phase::succeeded)
    {
        return recording_result::success();
    }

    return recording_result::failure(state == phase::failed ? recording_errc::failed
                                                            : recording_errc::incomplete);
}

/// @brief Preserve original diagnostics for existing coordinators.
void recording_task::verify() const
{
    const auto status = outcome();
    if (status.has_value())
    {
        return;
    }

    if (*status.error_if() == recording_errc::failed)
    {
        std::rethrow_exception(failure_);
    }

    throw std::logic_error("recording executor did not join every task");
}
} // namespace atlas::renderer
