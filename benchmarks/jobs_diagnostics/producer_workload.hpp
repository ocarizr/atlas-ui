/** @file @brief Persistent producer ownership, deterministic useful work and joined batches. */
#pragma once
#include <algorithm>
#include <array>
#include <atlas/diagnostics/logging.hpp>
#include <atlas/jobs/job_system.hpp>
#include <barrier>
#include <chrono>
#include <optional>
#include <threads.h>
#include <vector>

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
inline jobs::job_result execute(jobs::job_context& context, payload& input) noexcept
{
    auto access = context.try_access(jobs::write_access(std::span{input.destination, 1}));
    if (const auto* error = access.error_if())
    {
        return jobs::job_result::failure(*error);
    }

    input.destination->value = reference(input);
    return jobs::job_result::success();
}

/// @brief Explicit producer count and per-task useful work.
struct producer_options
{
    std::size_t count;  ///< Persistent submitting threads.
    std::size_t rounds; ///< Arithmetic iterations per callback.
};

/// @brief Timed duration and slowest producer, or the first refusal in producer order.
using wave_result = atlas::result<std::pair<long long, long long>, jobs::job_failure>;

/// @brief Own persistent producers and close the per-case pool before releasing result storage.
class producers
{
    /// @brief Stable thread entry context allocated before starting the first worker.
    struct producer
    {
        producers* owner{};   ///< Does not outlive the two barriers.
        std::size_t index{};  ///< Disjoint range of task slots.
        thrd_t thread{};      ///< Only successfully started threads are joined.
        long long duration{}; ///< Wall time through submission of the last accepted task.
        std::optional<jobs::job_failure> failure; ///< Cleared before every wave.
    };

  public:
    /// @brief Startup can fail without unwinding across previously started producers.
    producers(jobs::job_system& pool, producer_options options, diagnostics::logger* log = nullptr)
        : pool_{pool}, start_{static_cast<std::ptrdiff_t>(options.count + 1)},
          finish_{static_cast<std::ptrdiff_t>(options.count + 1)},
          results_(options.count * tasks_per_producer), handles_(results_.size()),
          rounds_{options.rounds}, log_{log}, threads_(options.count)
    {
        for (auto& client : threads_)
        {
            client.owner = this;
            client.index = started_;
            if (thrd_create(&client.thread, &run, &client) != thrd_success)
            {
                // Only the start barrier participates in a partial-start shutdown.
                for (auto missing = started_; missing < threads_.size(); ++missing)
                {
                    start_.arrive_and_drop();
                }

                break;
            }

            ++started_;
        }
    }

    /// @brief Join all producers before pool shutdown and release borrowed output storage last.
    ~producers()
    {
        stop_ = true;
        start_.arrive_and_wait();
        for (std::size_t i = 0; i < started_; ++i)
        {
            (void)thrd_join(threads_[i].thread, nullptr);
        }

        (void)pool_.try_shutdown();
    }

    /// @brief Time submission and cleanup, including retirement of partially admitted waves.
    [[nodiscard]] wave_result wave()
    {
        if (threads_.empty())
        {
            return wave_result::failure(jobs::job_failure{jobs::job_errc::invalid_range});
        }

        if (started_ != threads_.size())
        {
            return wave_result::failure(jobs::job_failure{jobs::job_errc::capacity_exceeded});
        }

        const auto begin = clock::now();
        start_.arrive_and_wait();
        finish_.arrive_and_wait();
        std::optional<jobs::job_failure> failure;
        long long slowest = 0;
        for (const auto& client : threads_)
        {
            slowest = std::max(slowest, client.duration);
            if (!failure && client.failure)
            {
                failure = client.failure;
            }
        }

        for (const auto& handle : handles_)
        {
            if (!handle.admission().has_value())
            {
                continue;
            }

            const auto completed = handle.wait_result();
            if (!failure && completed.error_if())
            {
                failure = *completed.error_if();
            }
        }

        const auto idle = pool_.try_wait_idle();
        std::fill(handles_.begin(), handles_.end(), jobs::task_handle{});
        if (failure)
        {
            return wave_result::failure(*failure);
        }

        if (const auto* error = idle.error_if())
        {
            return wave_result::failure(*error);
        }

        if (log_ && !log_->flush())
        {
            return wave_result::failure(jobs::job_failure{jobs::job_errc::delivery_failed});
        }

        const auto elapsed =
            std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - begin).count();
        for (std::size_t index = 0; index < results_.size(); ++index)
        {
            if (results_[index].value != reference(payload{nullptr, index + 1, rounds_}))
            {
                return wave_result::failure(
                    jobs::job_failure{jobs::job_errc::callback_failed, 0, index + 1});
            }
        }

        return wave_result::success(std::pair<long long, long long>{elapsed, slowest});
    }

  private:
    /// @brief A failed producer still reports completion so its peers cannot be stranded.
    static int run(void* context)
    {
        auto& client = *static_cast<producer*>(context);
        auto& owner = *client.owner;
        for (;;)
        {
            owner.start_.arrive_and_wait();
            if (owner.stop_)
            {
                return 0;
            }

            owner.submit(client);
            owner.finish_.arrive_and_wait();
        }
    }

    /// @brief Leave any rejected suffix empty and keep every admitted handle for the coordinator.
    void submit(producer& client)
    {
        client.failure.reset();
        const auto begin = clock::now();
        for (std::size_t index = client.index * tasks_per_producer;
             index < (client.index + 1) * tasks_per_producer; ++index)
        {
            auto handle = pool_.dispatcher().try_run(
                "probe", payload{&results_[index], index + 1, rounds_}, &execute);
            const auto admitted = handle.admission();
            if (const auto* error = admitted.error_if())
            {
                client.failure = *error;
                break;
            }

            handles_[index] = std::move(handle);
        }

        client.duration =
            std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - begin).count();
    }

    jobs::job_system& pool_;        ///< Pool outlives every producer and submitted payload.
    std::barrier<> start_, finish_; ///< Coordinator and all successfully started producers.
    std::vector<result> results_;   ///< Disjoint outputs reused for all waves.
    std::vector<jobs::task_handle> handles_; ///< Results retained until batch completion.
    std::size_t rounds_;                     ///< Fixed useful work per task.
    diagnostics::logger* log_;      ///< Optional async backend drained inside each measured wave.
    bool stop_{false};              ///< Published by the start barrier.
    std::vector<producer> threads_; ///< Addresses remain stable throughout worker lifetime.
    std::size_t started_{};         ///< Number of owned native threads.
};
} // namespace atlas::jobs_diagnostics::benchmarks::detail
