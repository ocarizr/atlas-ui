/** @file @brief Charge synchronous phases separately and audit releases after teardown. */
#pragma once
#include "../presentation/census.hpp"
#include <optional>

namespace atlas::behavior
{
/// @brief Zero bytes forbids all requests. A positive call limit also bounds churn.
struct budget
{
    std::size_t peak;             ///< Maximum simultaneous requested bytes.
    std::size_t calls = 0;        ///< Optional limit on allocation count.
    std::size_t checked_peak = 0; ///< Optional allowance for checked iterator proxies.
};

/// @brief One allocation cohort per phase, with the owner lifetime outside the timer.
class sample
{
    std::optional<presentation::census> window_; ///< Started explicitly before the operation.
  public:
    void start()
    {
        window_.emplace();
    } ///< Begin a new generation.

    /// @brief A zero ceiling requires allocation-free execution on every build.
    bool finish(std::string_view phase, std::size_t size, budget limit)
    {
        if (!window_)
        {
            return false;
        }

        const auto counts = window_->close();
        std::cout << phase << ',' << size << ',' << counts.calls << ',' << counts.requested << ','
                  << counts.peak << ',' << counts.live << ',' << window_->elapsed << '\n';
        if (!limit.peak)
        {
#if _ITERATOR_DEBUG_LEVEL
            if (limit.checked_peak)
            {
                return counts.peak <= limit.checked_peak;
            }
#endif
            return counts.calls == 0;
        }

#if defined(NDEBUG) && !_ITERATOR_DEBUG_LEVEL
        if (limit.calls && counts.calls > limit.calls)
        {
            std::cerr << phase << " exceeded " << limit.calls << " calls\n";
            return false;
        }
#endif
        return presentation::within_budget(phase, counts.peak, limit.peak);
    }

    bool balanced() const
    {
        return window_ && window_->balanced();
    } ///< All owners retired.
};
} // namespace atlas::behavior
