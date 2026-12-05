/** @file @brief Persistent producers retaining direct results and pumping their own callbacks. */
#pragma once

#include "allocation_counter.hpp"
#include <atlas/jobs/job_system.hpp>

#include <algorithm>
#include <barrier>
#include <chrono>
#include <thread>
#include <vector>

namespace atlas::jobs::workloads::storage_detail
{
/// @brief Same number of useful bodies per producer in all topologies.
constexpr std::size_t tasks = 128;
/// @brief Keep ordinary roots, ordered chains and roots with one registered callback distinct.
enum class topology : std::uint8_t
{
    roots,    ///< Independent sources without completion registrations.
    chain,    ///< One predecessor per source after the first, without completion registrations.
    callbacks ///< Independent sources, each with one origin-affine completion registration.
};

/// @brief Explicit pool/producer topology and useful arithmetic.
struct options
{
    std::size_t workers;   ///< Persistent worker count.
    std::size_t producers; ///< Persistent origin-thread count.
    std::size_t rounds;    ///< Arithmetic iterations; zero still declares access and writes output.
    topology shape;        ///< Every producer uses the same topology.
};

/// @brief Borrowed disjoint output and deterministic useful work.
struct input
{
    std::uint64_t* output; ///< Storage retained through idle and input cleanup.
    std::uint64_t seed;    ///< Logical index plus 42, independent of execution order.
    std::size_t rounds;    ///< Fixed arithmetic work per body.
};

/// @brief Shared sequential oracle and measured kernel.
inline std::uint64_t reference(input data)
{
    auto value = data.seed;
    for (std::size_t index = 0; index < data.rounds; ++index)
    {
        value = (value ^ (value >> 13U)) * 0x9e3779b185ebca87ULL + index;
    }

    return value;
}

/// @brief Declare the same disjoint writes in every case when checking is enabled.
inline void execute(job_context& context, input& data)
{
    auto guard = context.access(write_access(std::span{data.output, 1}));
    *data.output = reference(data);
}

/// @brief Timing fields refer only to uncounted waves; allocation fields only to census waves.
struct sample
{
    long long elapsed; ///< Start barrier through completion, idle and handle cleanup, nanoseconds.
    long long
        submission; ///< Maximum per-producer submission interval, including callback registration.
    allocation_counts allocations; ///< Successful requests/bytes, not live storage.
};

/// @brief Own warmed workers, persistent origins and all buffers borrowed by asynchronous work.
class producers
{
  public:
    /// @brief Start producers and preallocate retained handles outside measured intervals.
    explicit producers(options config)
        : config_{config}, pool_{config.workers},
          start_{static_cast<std::ptrdiff_t>(config.producers + 1)},
          finish_{static_cast<std::ptrdiff_t>(config.producers + 1)},
          values_(tasks * config.producers), handles_(values_.size()), callbacks_(values_.size()),
          calls_(config.producers), latencies_(config.producers), errors_(config.producers)
    {
        threads_.reserve(config.producers);
        try
        {
            for (std::size_t index = 0; index < config.producers; ++index)
            {
                threads_.emplace_back(
                    [&, index]
                    {
                        run(index);
                    });
            }
        }
        catch (...)
        {
            stop_ = true;
            for (auto missing = threads_.size(); missing < config.producers; ++missing)
            {
                start_.arrive_and_drop();
            }

            start_.arrive_and_wait();
            threads_.clear();
            throw;
        }
    }

    /// @brief Stop origins, drain workers and join before releasing borrowed output vectors.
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

    /// @brief Run one wave, then check output and callback delivery outside the measured interval.
    sample wave(bool census = false)
    {
        std::fill(values_.begin(), values_.end(), 0);
        std::fill(calls_.begin(), calls_.end(), 0);
        const auto submitted = pool_.statistics().submitted;
        if (census)
        {
            begin_allocation_counting();
        }

        const auto begin = clock::now();
        start_.arrive_and_wait();
        finish_.arrive_and_wait();
        pool_.wait_idle();
        std::fill(handles_.begin(), handles_.end(), task_handle{});
        std::fill(callbacks_.begin(), callbacks_.end(), task_handle{});
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - begin).count();
        const auto allocations = census ? end_allocation_counting() : allocation_counts{};
        for (const auto& error : errors_)
        {
            if (error)
            {
                std::rethrow_exception(error);
            }
        }

        for (std::size_t index = 0; index < values_.size(); ++index)
        {
            if (values_[index] != reference({nullptr, index + 42, config_.rounds}))
            {
                throw std::runtime_error{"Task storage study output mismatch"};
            }
        }

        const auto notifications = config_.shape == topology::callbacks;
        for (const auto count : calls_)
        {
            if (count != (notifications ? tasks : 0))
            {
                throw std::runtime_error{"Task storage study lost callback delivery"};
            }
        }

        if (pool_.statistics().submitted - submitted != values_.size() * (notifications ? 2U : 1U))
        {
            throw std::runtime_error{"Task storage study task count mismatch"};
        }

        return {elapsed, *std::max_element(latencies_.begin(), latencies_.end()), allocations};
    }

  private:
    /// @brief Monotonic clock for both producer and coordinator intervals.
    using clock = std::chrono::steady_clock;

    /// @brief Submit a retained batch and pump notification delivery on its originating thread.
    void run(std::size_t producer)
    {
        const auto jobs = pool_.dispatcher();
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
                const auto offset = producer * tasks;
                for (std::size_t local = 0; local < tasks; ++local)
                {
                    const auto index = offset + local;
                    input data{&values_[index], index + 42, config_.rounds};
                    handles_[index] = config_.shape == topology::chain && local
                                          ? jobs.after(handles_[index - 1], "task", data, &execute)
                                          : jobs.run("task", data, &execute);
                    if (config_.shape == topology::callbacks)
                    {
                        callbacks_[index] = jobs.callbacks().on_complete(
                            handles_[index], "notice", &calls_[producer],
                            [](job_context&, const task_handle& source, std::size_t*& calls)
                            {
                                if (source.status() != job_status::succeeded)
                                {
                                    throw std::runtime_error{"Task storage source failed"};
                                }

                                ++*calls;
                            });
                    }
                }

                latencies_[producer] =
                    std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - begin)
                        .count();
                for (std::size_t local = 0; local < tasks; ++local)
                {
                    const auto index = offset + local;
                    (config_.shape == topology::callbacks ? callbacks_[index] : handles_[index])
                        .wait();
                }
            }
            catch (...)
            {
                errors_[producer] = std::current_exception();
                // Finish accepted sources before pumping their registrations. Empty result slots
                // occur if preparation failed partway through the batch; they are not waitable.
                for (std::size_t local = 0; local < tasks; ++local)
                {
                    try
                    {
                        handles_[producer * tasks + local].wait();
                    }
                    catch (const std::logic_error&)
                    { /* Unsubmitted slot. */
                        continue;
                    }
                    catch (const job_error&)
                    { /* Preserve the original producer error. */
                        continue;
                    }
                }

                (void)pool_.dispatch_callbacks();
            }

            finish_.arrive_and_wait();
        }
    }

    options config_;  ///< Fixed dimensions for all waves.
    job_system pool_; ///< Explicitly drained before any borrowed member storage is released.
    std::barrier<> start_, finish_;     ///< Publish configuration, output and stop state.
    std::vector<std::uint64_t> values_; ///< Disjoint logical outputs, retained through cleanup.
    std::vector<task_handle> handles_, callbacks_; ///< Retained source and notification results.
    std::vector<std::size_t> calls_;   ///< Only the owning producer executes its notifications.
    std::vector<long long> latencies_; ///< Per-producer batch submission intervals.
    std::vector<std::exception_ptr> errors_; ///< Producer failures rethrown by the coordinator.
    bool stop_{false};                       ///< Published by the start barrier.
    std::vector<std::jthread> threads_;      ///< Joined before pool and payload destruction.
};
} // namespace atlas::jobs::workloads::storage_detail
