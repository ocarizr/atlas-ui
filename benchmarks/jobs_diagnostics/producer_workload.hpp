/** @file @brief Persistent producer ownership, deterministic useful work and joined batches. */
#pragma once
#include <algorithm>
#include <array>
#include <atlas/diagnostics/logging.hpp>
#include <atlas/jobs/job_system.hpp>
#include <barrier>
#include <chrono>
#include <thread>

namespace atlas::jobs_diagnostics::benchmarks::detail
{
using clock = std::chrono::steady_clock;       ///< Monotonic producer/coordinator clock.
constexpr std::size_t tasks_per_producer = 64; ///< Fixed equal work for producer scaling.

/// @brief Cache-line-isolated output prevents adjacent producers creating artificial false sharing.
struct alignas(64) result
{
    std::uint64_t value{0};              ///< Deterministic arithmetic result.
    std::array<std::byte, 56> padding{}; ///< Explicit platform-independent extent.
};

/// @brief Borrowed disjoint destination and explicit useful-work cost.
struct payload
{
    result* destination; ///< Preallocated output retained through batch completion.
    std::uint64_t input; ///< Seeded by logical task index rather than worker order.
    std::size_t rounds;  ///< Zero and nonzero work are reported separately.
};

/// @brief Equivalent sequential kernel used outside measured intervals.
inline std::uint64_t reference(const payload& input)
{
    auto value = input.input;
    for (std::size_t index = 0; index < input.rounds; ++index)
    {
        value = (value ^ (value >> 13U)) * 0x9e3779b185ebca87ULL + index;
    }

    return value;
}

/// @brief Exercise declared-access checking when compiled in, with identical useful arithmetic.
inline void execute(jobs::job_context& context, payload& input)
{
    auto access = context.access(jobs::write_access(std::span{input.destination, 1}));
    input.destination->value = reference(input);
}

/// @brief Explicit producer count and per-task useful work.
struct producer_options
{
    std::size_t count;  ///< Persistent submitting threads.
    std::size_t rounds; ///< Arithmetic iterations per callback.
};

/// @brief Own persistent producers and close the per-case pool before releasing result storage.
class producers
{
  public:
    /// @brief Construct all producer threads outside timing and allocation intervals.
    producers(jobs::job_system& pool, producer_options options, diagnostics::logger* log = nullptr)
        : pool_{pool}, start_{static_cast<std::ptrdiff_t>(options.count + 1)},
          finish_{static_cast<std::ptrdiff_t>(options.count + 1)},
          results_(options.count * tasks_per_producer), handles_(results_.size()),
          submission_(options.count), errors_(options.count), rounds_{options.rounds}, log_{log}
    {
        threads_.reserve(options.count);
        try
        {
            for (std::size_t producer = 0; producer < options.count; ++producer)
            {
                threads_.emplace_back(
                    [&, producer]
                    {
                        while (true)
                        {
                            start_.arrive_and_wait();
                            if (stop_)
                            {
                                return;
                            }

                            const auto begin = clock::now();
                            try
                            {
                                for (std::size_t index = producer * tasks_per_producer;
                                     index < (producer + 1) * tasks_per_producer; ++index)
                                {
                                    handles_[index] = pool_.dispatcher().run(
                                        "probe", payload{&results_[index], index + 1, rounds_},
                                        &execute);
                                }
                            }
                            catch (...)
                            {
                                errors_[producer] = std::current_exception();
                            }

                            submission_[producer] =
                                std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() -
                                                                                     begin)
                                    .count();
                            finish_.arrive_and_wait();
                        }
                    });
            }
        }
        catch (...)
        {
            stop_ = true;
            for (std::size_t missing = threads_.size(); missing < options.count; ++missing)
            {
                start_.arrive_and_drop();
            }

            start_.arrive_and_wait();
            threads_.clear();
            throw;
        }
    }

    /// @brief Stop producers and join case workers before their borrowed outputs are destroyed.
    ~producers()
    {
        stop_ = true;
        start_.arrive_and_wait();
        threads_.clear();
        try
        {
            pool_.shutdown();
        }
        catch (...)
        {
            std::terminate();
        }
    }

    /// @brief Time submission, dispatch, waits and handle cleanup, with correctness checked
    /// afterward.
    std::pair<long long, long long> wave()
    {
        const auto begin = clock::now();
        start_.arrive_and_wait();
        finish_.arrive_and_wait();
        for (const auto& error : errors_)
        {
            if (error)
            {
                pool_.wait_idle();
                std::rethrow_exception(error);
            }
        }

        for (const auto& handle : handles_)
        {
            handle.wait();
        }

        pool_.wait_idle();
        if (log_ && !log_->flush())
        {
            throw std::runtime_error{"Overhead logging did not drain"};
        }

        std::fill(handles_.begin(), handles_.end(), jobs::task_handle{});
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - begin).count();
        for (std::size_t index = 0; index < results_.size(); ++index)
        {
            if (results_[index].value != reference(payload{nullptr, index + 1, rounds_}))
            {
                throw std::runtime_error{"Overhead workload output differs from sequential work"};
            }
        }

        return {elapsed, *std::max_element(submission_.begin(), submission_.end())};
    }

  private:
    jobs::job_system& pool_; ///< Pool outlives every producer and submitted payload.
    std::barrier<> start_,
        finish_;                  ///< Every wave has deterministic coordinator/producer boundaries.
    std::vector<result> results_; ///< Disjoint outputs reused for all waves.
    std::vector<jobs::task_handle> handles_; ///< Results retained until batch completion.
    std::vector<long long>
        submission_; ///< Slowest-producer interval, separate from end-to-end time.
    std::vector<std::exception_ptr>
        errors_;               ///< Producer failures rethrown only on the coordinator.
    std::size_t rounds_;       ///< Fixed useful work per task.
    diagnostics::logger* log_; ///< Optional async backend drained inside each measured wave.
    bool stop_{false};         ///< Published by the start barrier.
    std::vector<std::jthread> threads_; ///< Stopped/joined before any borrowed member is destroyed.
};

} // namespace atlas::jobs_diagnostics::benchmarks::detail
