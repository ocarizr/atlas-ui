/** @file @brief Persistent experiment producers with joined, exception-safe output ownership. */
#pragma once

#include "allocation_counter.hpp"
#include "range_strategies.hpp"

#include <barrier>
#include <chrono>
#include <memory>
#include <thread>
#include <vector>

namespace atlas::jobs::workloads::range_detail
{
/// @brief Monotonic clock; no wall clock adjustments affect duration samples.
using clock = std::chrono::steady_clock;

/// @brief Raw per-wave evidence; census and timing come from separate waves.
struct wave_result
{
    long long elapsed;    ///< Barrier release through idle and handle release, nanoseconds.
    long long submission; ///< Slowest producer's root submit (or sequential kernel) interval.
    std::size_t tasks;    ///< Actual submitted task delta, including roots.
    std::size_t remaining_records; ///< Admission records after idle and result release.
    std::size_t peak_records; ///< Cumulative runtime peak; meaningful only with bounded admission.
    allocation_counts allocations; ///< Populated only for a separate census wave.
};

/// @brief Keep workers, producers and output vectors alive across strategy rotations.
class producers
{
  public:
    /// @brief Prepare borrowed inputs and start persistent producers outside measured intervals.
    /// @param options Fixed range, useful-work and producer/worker dimensions for this case.
    /// @param bounded Enable the 65,536-record budget for separate lifecycle validation.
    explicit producers(const case_options& options, bool bounded = false)
        : pool_{runtime_options(options.workers, bounded)},
          start_{static_cast<std::ptrdiff_t>(options.count + 1)},
          finish_{static_cast<std::ptrdiff_t>(options.count + 1)}, values_(options.count),
          handles_(options.count), submission_(options.count), errors_(options.count)
    {
        const auto [size, grain, rounds, workers, count, uneven] = options;
        for (std::size_t producer = 0; producer < count; ++producer)
        {
            auto& values = values_[producer];
            values.resize(size);
            for (std::size_t index = 0; index < size; ++index)
            {
                values[index] =
                    element{index + 42, rounds * (uneven && index < size / 4 ? 8U : 1U), 0};
            }

            inputs_.push_back(std::make_unique<range_input>(std::span{values}, grain, workers));
        }

        threads_.reserve(count);
        try
        {
            for (std::size_t producer = 0; producer < count; ++producer)
            {
                threads_.emplace_back(
                    [&, producer]
                    {
                        run(producer);
                    });
            }
        }
        catch (...)
        {
            stop_ = true;
            for (auto missing = threads_.size(); missing < count; ++missing)
            {
                start_.arrive_and_drop();
            }

            start_.arrive_and_wait();
            threads_.clear();
            throw;
        }
    }

    /// @brief Stop coordinators and workers before any borrowed member storage is destroyed.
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

    /// @brief Join one wave and release handles before checking output against the shared kernel.
    ///
    /// Elapsed time includes barriers, submission, joins, idle and handle release. Output poisoning
    /// and verification are outside timing and census windows. Producer/job errors are rethrown
    /// on the coordinator after accepted work drains.
    /// @param mode Assignment used by every producer in this wave.
    /// @param census Count allocation requests in this separate wave; ignore its timing fields.
    wave_result wave(strategy mode, bool census = false)
    {
        mode_ = mode;
        for (const auto& input : inputs_)
        {
            input->next.store(0, std::memory_order_relaxed);
            for (auto& value : input->values)
            {
                value.output = ~reference(value);
            }
        }

        const auto submitted = pool_.statistics().submitted;
        if (census)
        {
            begin_allocation_counting();
        }

        const auto begin = clock::now();
        start_.arrive_and_wait();
        finish_.arrive_and_wait();
        std::exception_ptr failure;
        for (const auto& error : errors_)
        {
            if (error)
            {
                failure = error;
            }
        }

        try
        {
            for (std::size_t index = 0; index < handles_.size(); ++index)
            {
                if (mode != strategy::sequential && !errors_[index])
                {
                    handles_[index].wait();
                }
            }
        }
        catch (...)
        {
            failure = std::current_exception();
        }

        pool_.wait_idle();
        std::fill(handles_.begin(), handles_.end(), task_handle{});
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - begin);
        const auto allocations = census ? end_allocation_counting() : allocation_counts{};
        if (failure)
        {
            std::rethrow_exception(failure);
        }

        for (const auto& input : inputs_)
        {
            for (const auto& value : input->values)
            {
                if (value.output != reference(value))
                {
                    throw std::runtime_error{"Range strategy output differs from sequential work"};
                }
            }
        }

        const auto stats = pool_.statistics();
        if (stats.admission_records != 0)
        {
            throw std::runtime_error{"Range strategy retained records after joined cleanup"};
        }

        return {elapsed.count(),
                *std::max_element(submission_.begin(), submission_.end()),
                stats.submitted - submitted,
                stats.admission_records,
                stats.admission_peak,
                allocations};
    }

  private:
    /// @brief Keep admission instrumentation out of primary timing and allocation waves.
    static job_system_options runtime_options(std::size_t workers, bool bounded)
    {
        job_system_options result;
        result.worker_count = workers;
        result.max_admission_records = bounded ? 65536 : 0;
        return result;
    }

    /// @brief Publish one producer's submission/error before releasing the completion barrier.
    void run(std::size_t producer)
    {
        while (true)
        {
            start_.arrive_and_wait();
            if (stop_)
            {
                return;
            }

            errors_[producer] = {};
            const auto begin = clock::now();
            try
            {
                auto& input = *inputs_[producer];
                if (mode_ == strategy::sequential)
                {
                    const auto chunks = input.values.size() / input.grain +
                                        (input.values.size() % input.grain != 0);
                    for (std::size_t chunk = 0; chunk < chunks; ++chunk)
                    {
                        execute_chunk(nullptr, input, chunk);
                    }
                }
                else
                {
                    handles_[producer] = submit(pool_.dispatcher(), input, mode_);
                }
            }
            catch (...)
            {
                errors_[producer] = std::current_exception();
            }

            submission_[producer] =
                std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - begin).count();
            finish_.arrive_and_wait();
        }
    }

    job_system pool_;               ///< Explicitly shut down before borrowed payloads are released.
    std::barrier<> start_, finish_; ///< Synchronize strategy selection, outputs and stop flag.
    std::vector<std::vector<element>> values_;         ///< Producer-owned disjoint output storage.
    std::vector<std::unique_ptr<range_input>> inputs_; ///< Stable addresses for asynchronous jobs.
    std::vector<task_handle>
        handles_; ///< Root results retained until idle, then released in-window.
    std::vector<long long> submission_;      ///< Disjoint producer intervals, not their sum.
    std::vector<std::exception_ptr> errors_; ///< Producer errors rethrown on the coordinator.
    strategy mode_{strategy::sequential};    ///< Published at the start barrier.
    bool stop_{false};                       ///< Published at the start barrier.
    std::vector<std::jthread> threads_;      ///< Joined before member storage destruction.
};
} // namespace atlas::jobs::workloads::range_detail
