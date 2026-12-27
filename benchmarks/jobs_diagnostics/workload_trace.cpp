/** @file @brief Representative contention/queue/join capture with immutable seeded range work. */
#include "../jobs/range_strategies.hpp"
#include "overhead_study.hpp"
#include <atlas/jobs/job_system.hpp>
#include <atlas/jobs_diagnostics/causal_trace.hpp>
#include <barrier>
#include <threads.h>

namespace atlas::jobs_diagnostics::benchmarks
{
namespace
{
constexpr std::size_t grain = 32; ///< Stable trace chunk size.
using jobs::workloads::range_detail::element;
using jobs::workloads::range_detail::reference;

/// @brief Stable storage until every started producer has joined.
struct trace_input
{
    jobs::job_system* pool{};    ///< Shared scheduler.
    std::barrier<>* start{};     ///< Release all admitted producers together.
    std::span<element> elements; ///< Exclusive producer output.
};

/// @brief Return the checked range completion code to the joining coordinator.
int submit(void* opaque) noexcept
{
    auto& input = *static_cast<trace_input*>(opaque);
    input.start->arrive_and_wait();
    const auto wave =
        input.pool->dispatcher().try_parallel_for("traced ranges", input.elements, grain,
                                                  [](jobs::job_context&, std::span<element>& batch)
                                                  {
                                                      for (auto& item : batch)
                                                      {
                                                          item.output = reference(item);
                                                      }
                                                  });
    return wave.wait_result().has_value() ? 0 : 1;
}
} // namespace

/// @brief Intrusive native capture is collected separately from uninstrumented performance runs.
bool workload_trace(std::ostream& output)
{
    constexpr std::size_t size = 8192, count = 4;
    std::array<std::vector<element>, count> inputs;
    for (std::size_t producer = 0; producer < count; ++producer)
    {
        inputs[producer].resize(size);
        for (std::size_t index = 0; index < size; ++index)
        {
            inputs[producer][index] = {42 + index + producer * size, 8, 0};
        }
    }

    jobs::job_system_options options;
    options.worker_count = 4;
    options.trace_capacity = count * (1 + size / grain);
    jobs::job_system pool{options};
    if (!pool.initialization().has_value())
    {
        return false;
    }

    std::barrier start{static_cast<std::ptrdiff_t>(count + 1)};
    std::array<trace_input, count> state{};
    std::array<thrd_t, count> producers{};
    std::size_t started = 0;
    for (; started < count; ++started)
    {
        state[started] = {&pool, &start, inputs[started]};
        if (thrd_create(&producers[started], &submit, &state[started]) != thrd_success)
        {
            break;
        }
    }

    for (auto missing = started; missing < count; ++missing)
    {
        start.arrive_and_drop();
    }

    start.arrive_and_wait();
    bool complete = started == count;
    for (std::size_t index = 0; index < started; ++index)
    {
        int status = 1;
        if (thrd_join(producers[index], &status) != thrd_success || status != 0)
        {
            complete = false;
        }
    }

    if (!pool.try_shutdown().has_value() || !complete)
    {
        return false;
    }

    for (const auto& producer : inputs)
    {
        for (const auto& item : producer)
        {
            if (item.output != reference(item))
            {
                return false;
            }
        }
    }

    const auto report = pool.trace_report();
    if (report.pending || report.dropped || report.tasks.size() != options.trace_capacity)
    {
        return false;
    }

    const std::array captures{causal_capture{report, 1}};
    return write_causal_trace(output, captures) == trace_status::success;
}
} // namespace atlas::jobs_diagnostics::benchmarks
