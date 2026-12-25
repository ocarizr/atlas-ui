/** @file @brief Recording policies and exact-once task publication. */
#include <atlas/renderer/recording.hpp>

namespace atlas::renderer
{
/// @brief Collect a stable terminal result without re-executing any failed command.
recording_result recording_task::try_run() noexcept
{
    auto pending = phase::pending;
    if (!state_.compare_exchange_strong(pending, phase::running))
    {
        return recording_result::failure(recording_errc::already_started);
    }

    const bool recorded = record();
    state_.store(recorded ? phase::succeeded : phase::failed, std::memory_order_release);
    return recorded ? recording_result::success()
                    : recording_result::failure(recording_errc::failed);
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

} // namespace atlas::renderer
