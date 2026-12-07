/** @file @brief Checked GPU/steady-clock correlation independent of native SDK types. */
#pragma once
#include <atlas/diagnostics/profiling.hpp>
#include <cmath>
#include <optional>

namespace atlas::renderer::detail
{
/// @brief One native GPU/QPC calibration translated through a measured QPC/steady bridge.
struct gpu_clock_sample
{
    std::uint64_t gpu = 0;                        ///< Queue clock ticks.
    diagnostics::profiler::clock::time_point cpu; ///< Corresponding steady-clock instant.
    std::chrono::nanoseconds uncertainty{};       ///< CPU bridge bracket width.
};

/// @brief Reject stale/disjoint clocks rather than stretching GPU durations to fit CPU time.
inline std::optional<
    std::pair<diagnostics::profiler::clock::time_point, diagnostics::profiler::clock::time_point>>
correlate_gpu(const gpu_clock_sample& first, const gpu_clock_sample& last, std::uint64_t frequency,
              std::uint64_t begin, std::uint64_t end)
{
    using namespace std::chrono;
    if (!frequency || begin < first.gpu || end < begin || end > last.gpu || last.gpu < first.gpu ||
        last.cpu < first.cpu || last.cpu - first.cpu > seconds{60} ||
        first.uncertainty < nanoseconds::zero() || last.uncertainty < nanoseconds::zero() ||
        first.uncertainty > milliseconds{1} || last.uncertainty > milliseconds{1})
    {
        return std::nullopt;
    }

    const auto elapsed = static_cast<double>(last.gpu - first.gpu) / static_cast<double>(frequency);
    const auto drift = std::abs(elapsed - duration<double>(last.cpu - first.cpu).count());
    if (drift > duration<double>(milliseconds{2} + first.uncertainty + last.uncertainty).count())
    {
        return std::nullopt;
    }

    const auto map = [&](std::uint64_t ticks)
    {
        return first.cpu +
               duration_cast<diagnostics::profiler::clock::duration>(duration<double>(
                   static_cast<double>(ticks - first.gpu) / static_cast<double>(frequency)));
    };
    return std::pair{map(begin), map(end)};
}
} // namespace atlas::renderer::detail
