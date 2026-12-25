/** @file @brief Representative contention/queue/join capture with immutable seeded range work. */
#include "../jobs/range_strategies.hpp"
#include "overhead_study.hpp"
#include <atlas/jobs/job_system.hpp>
#include <atlas/jobs_diagnostics/causal_trace.hpp>
#include <barrier>
#include <thread>

namespace atlas::jobs_diagnostics::benchmarks
{
/// @brief Intrusive native capture is collected separately from uninstrumented performance runs.
bool workload_trace(std::ostream& output)
{
    using jobs::workloads::range_detail::element;
    using jobs::workloads::range_detail::reference;
    constexpr std::size_t size = 8192, grain = 32, count = 4;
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
    std::array<std::exception_ptr, count> errors{};
    std::barrier start{static_cast<std::ptrdiff_t>(count + 1)};
    std::vector<std::jthread> producers;
    producers.reserve(count);
    try
    {
        for (std::size_t index = 0; index < count; ++index)
        {
            producers.emplace_back(
                [&, index]
                {
                    start.arrive_and_wait();
                    try
                    {
                        pool.dispatcher()
                            .parallel_for("traced ranges", std::span{inputs[index]}, grain,
                                          [](jobs::job_context&, std::span<element>& batch)
                                          {
                                              for (auto& item : batch)
                                              {
                                                  item.output = reference(item);
                                              }
                                          })
                            .wait();
                    }
                    catch (...)
                    {
                        errors[index] = std::current_exception();
                    }
                });
        }
    }
    catch (...)
    {
        for (auto missing = producers.size(); missing < count; ++missing)
        {
            start.arrive_and_drop();
        }

        start.arrive_and_wait();
        producers.clear();
        throw;
    }

    start.arrive_and_wait();
    producers.clear();
    pool.shutdown();
    for (const auto& error : errors)
    {
        if (error)
        {
            std::rethrow_exception(error);
        }
    }

    for (const auto& producer : inputs)
    {
        for (const auto& item : producer)
        {
            if (item.output != reference(item))
            {
                throw std::runtime_error{"Workload trace changed seeded output"};
            }
        }
    }

    const auto report = pool.trace_report();
    if (report.pending || report.dropped || report.tasks.size() != options.trace_capacity)
    {
        throw std::runtime_error{"Workload trace is incomplete"};
    }

    const std::array captures{causal_capture{report, 1}};
    return write_causal_trace(output, captures) == trace_status::success;
}
} // namespace atlas::jobs_diagnostics::benchmarks
