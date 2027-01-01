/** @file @brief Isolated allocation windows for the presentation probes. */
#pragma once
#include "../jobs_diagnostics/memory_counter.hpp"
#include <chrono>
#include <iostream>
#include <string_view>

namespace atlas::presentation
{
/// @brief Limit the measured workload on the same ABI as the published reference runs.
inline bool within_budget(std::string_view phase, std::size_t peak, std::size_t ceiling)
{
#if defined(_WIN64) && defined(NDEBUG) && _ITERATOR_DEBUG_LEVEL == 0
    constexpr bool enforce = true;
#else
    constexpr bool enforce = false;
#endif
    if constexpr (enforce)
    {
        if (!peak || peak > ceiling)
        {
            std::cerr << phase << " peak " << peak << " outside 1.." << ceiling << " bytes\n";
            return false;
        }
    }

    return true;
}

/// @brief Sample a synchronous operation and recheck late frees after its owners retire.
class census
{
    using clock = std::chrono::steady_clock; ///< Instrumented wall clock.
    std::size_t id_ = jobs_diagnostics::benchmarks::begin_memory_census(); ///< Distinct cohort.
    clock::time_point start_ = clock::now();                               ///< Excludes CSV output.
  public:
    double elapsed{}; ///< Microseconds before closing the window.

    jobs_diagnostics::benchmarks::memory_snapshot close()
    {
        elapsed = std::chrono::duration<double, std::micro>(clock::now() - start_).count();
        jobs_diagnostics::benchmarks::pause_memory_census();
        return jobs_diagnostics::benchmarks::read_memory_census(id_);
    } ///< Stop charging new requests. Later frees still count.

    bool balanced() const
    {
        const auto end = jobs_diagnostics::benchmarks::read_memory_census(id_);
        if (!id_ || end.live || end.calls != end.frees)
        {
            std::cerr << "Window " << id_ << " retained " << end.live << " bytes, " << end.calls
                      << " calls and " << end.frees << " frees\n";
            return false;
        }

        return true;
    } ///< Call only after releasing the measured owners.
};
} // namespace atlas::presentation
