/** @file @brief Unblocked diamond wall times without replacement allocation operators. */
#include "audit_runtime.hpp"
#include <algorithm>

namespace atlas::jobs_diagnostics::benchmarks
{
/// @brief Include submission, execution, observer drain and release of client results.
bool measure_latency(scenario mode, std::size_t width)
{
    runtime services{mode, width};
    if (!services.pool.initialization().has_value())
    {
        return false;
    }

    constexpr auto warmups = 5U;
    std::array<double, 100> samples{};
    for (std::size_t i = 0; i < samples.size() + warmups; ++i)
    {
        const auto start = std::chrono::steady_clock::now();
        {
            diamond work{width, false};
            const bool accepted = work.submit(services.pool, mode.kind);
            if (!work.finish(services.pool, mode.kind) || !accepted)
            {
                return false;
            }
        }
        const auto elapsed = std::chrono::steady_clock::now() - start;
        if (!services.verify(i + 1))
        {
            return false;
        }

        if (services.profile)
        {
            services.profile->clear();
        }

        if (i >= warmups)
        {
            samples[i - warmups] = std::chrono::duration<double, std::micro>(elapsed).count();
        }
    }

    std::ranges::sort(samples);
    std::printf("%s,%zu,%.2f,%.2f,%.2f\n", mode.name, width, samples[49], samples[94], samples[98]);
    return services.pool.try_shutdown().has_value();
}
} // namespace atlas::jobs_diagnostics::benchmarks

/// @brief Percentiles are local observations only.
int main()
{
    std::puts("case,width,p50_us,p95_us,p99_us");
    return atlas::jobs_diagnostics::benchmarks::run_matrix(
        atlas::jobs_diagnostics::benchmarks::measure_latency);
}
