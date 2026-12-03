/** @file @brief Bounded graphics smoke progress observed with an injectable steady clock. */
#pragma once
#include <chrono>
#include <cstdint>

namespace atlas::editor
{
/// @brief Main-thread smoke deadline; observations never wait or access graphics resources.
class graphics_smoke_watchdog
{
  public:
    /// @brief Allow thirty seconds for instrumented startup and the first actual presentation.
    explicit graphics_smoke_watchdog(std::chrono::steady_clock::time_point started)
        : deadline_(started + std::chrono::seconds{30})
    {
    }

    /// @brief Allow ten seconds after new progress; three presentations complete the exercise.
    bool expired(std::chrono::steady_clock::time_point now, std::uint64_t presented)
    {
        if (presented >= 3)
        {
            return false;
        }

        if (presented > presented_)
        {
            presented_ = presented;
            deadline_ = now + std::chrono::seconds{10};
        }

        return now >= deadline_;
    }

  private:
    std::chrono::steady_clock::time_point deadline_; ///< Last permitted progress observation.
    std::uint64_t presented_ = 0; ///< Last count; repeated polls never extend the deadline.
};
} // namespace atlas::editor
