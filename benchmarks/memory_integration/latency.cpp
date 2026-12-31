/** @file @brief Wall time without global allocation observers or timing gates. */
#include "workload.hpp"
#include <algorithm>
#include <chrono>

namespace atlas::memory::benchmarks
{
namespace
{
/// @brief Time only submission through complete worker retirement, before checking the bytes.
bool measure(workload shape, const diagnostics::services& sinks)
{
    using clock = std::chrono::steady_clock; ///< Monotonic time for each complete batch.
    session value{shape, false, sinks};
    constexpr std::size_t warmups = 5;
    std::array<double, 100> samples{};
    for (std::size_t i = 0; i < samples.size() + warmups; ++i)
    {
        const auto start = clock::now();
        const auto accepted = value.read_batch();
        const auto elapsed = clock::now() - start;
        if (!accepted || !value.verify() || !value.release())
        {
            return false;
        }

        if (i >= warmups)
        {
            samples[i - warmups] = std::chrono::duration<double, std::micro>(elapsed).count();
        }
    }

    std::ranges::sort(samples);
    std::printf("%zu,%zu,%zu,%d,%.2f,%.2f,%.2f\n", shape.bytes, shape.width, shape.workers,
                static_cast<int>(!!sinks.profile), samples[49], samples[94], samples[98]);
    return true;
}
} // namespace
} // namespace atlas::memory::benchmarks

/// @brief Report nearest-rank percentiles per complete batch.
int main()
{
    std::puts("bytes,width,workers,profile,p50_us,p95_us,p99_us");
    return atlas::memory::benchmarks::run_cases(atlas::memory::benchmarks::measure);
}
