/** @file @brief Benchmark-only range ownership and chunk assignment alternatives. */
#pragma once

#include <atlas/jobs/job_system.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <span>
#include <string_view>

namespace atlas::jobs::workloads::range_detail
{
/// @brief Benchmark-only assignments; selecting a strategy does not change production policy.
enum class strategy : std::uint8_t
{
    sequential, ///< Equivalent useful work on the producer without scheduler admission.
    chunks,     ///< Supported parallel_for with one observable task per chunk.
    partitions, ///< Bounded runners owning contiguous chunk intervals.
    cyclic,     ///< Bounded runners owning strided chunk indices without shared claims.
    claim_1,    ///< Bounded runners claiming one chunk per relaxed atomic increment.
    claim_8,    ///< Bounded runners claiming eight chunks per relaxed atomic increment.
    single_task ///< Supported explicit policy executing logical chunks on a scheduled root.
};
/// @brief Base traversal order; sample_case applies offsets and alternating traversal directions.
constexpr std::array strategies{strategy::sequential, strategy::chunks,  strategy::partitions,
                                strategy::cyclic,     strategy::claim_1, strategy::claim_8,
                                strategy::single_task};
/// @brief Stable XML values; never derived from implementation type names.
constexpr std::array<std::string_view, 7> names{"sequential", "chunks",  "partitions", "cyclic",
                                                "claim_1",    "claim_8", "single_task"};

/// @brief Named experiment dimensions prevent swapping adjacent integer constructor arguments.
struct case_options
{
    std::size_t size;    ///< Elements per producer.
    std::size_t grain;   ///< Logical chunk size.
    std::size_t rounds;  ///< Regular useful work per element.
    std::size_t workers; ///< Persistent pool size.
    std::size_t count;   ///< Persistent external producer count.
    bool uneven;         ///< Cluster heavy work in the first quarter.
};

/// @brief Identical input/output layout and arithmetic for every alternative.
struct element
{
    std::uint64_t seed;   ///< Repeatable logical index plus explicit seed.
    std::size_t rounds;   ///< Uneven work is encoded outside measured intervals.
    std::uint64_t output; ///< Checked by a separate pass using the same kernel after every wave.
};

/// @brief Fixed input and preallocated output retained through all producer/worker joins.
struct range_input
{
    std::span<element> values;        ///< Each producer owns a disjoint output vector.
    std::size_t grain;                ///< Same logical chunks for every strategy.
    std::size_t workers;              ///< Upper bound on runner tasks per range.
    std::atomic<std::size_t> next{0}; ///< One shared counter per producer, never global.
};

/// @brief Evaluate seeded arithmetic shared by the measured paths and the verification pass.
inline std::uint64_t reference(const element& input)
{
    auto value = input.seed;
    for (std::size_t round = 0; round < input.rounds; ++round)
    {
        value = (value ^ (value >> 13U)) * 0x9e3779b185ebca87ULL + round;
    }

    return value;
}

/// @brief Execute one logical chunk; jobified work checks cancellation and declares write access.
/// @param context Executor context, or null for the sequential producer path without job checks.
/// @param input Borrowed range whose elements remain alive until all workers join.
/// @param chunk Valid zero-based chunk index within the fixed case's range.
inline job_result execute_chunk(job_context* context, range_input& input,
                                std::size_t chunk) noexcept
{
    const auto start = chunk * input.grain;
    const auto values =
        input.values.subspan(start, std::min(input.grain, input.values.size() - start));
    const auto write = [&]
    {
        for (std::size_t index = 0; index < values.size(); ++index)
        {
            values[index].output = reference(values[index]);
        }
    };
    if (context)
    {
        if (context->stop_requested())
        {
            return job_result::failure(job_failure{job_errc::cancelled});
        }

        auto guard = context->try_access(write_access(values));
        if (const auto* error = guard.error_if())
        {
            return job_result::failure(*error);
        }

        write();
    }
    else
    {
        write();
    }

    return job_result::success();
}

/// @brief Explicit borrowed input plus runner assignment, retained by its attached scope.
struct runner_input
{
    range_input* input; ///< Producer storage outlives root and every descendant.
    strategy mode;      ///< Assignment algorithm; does not change the arithmetic kernel.
    std::size_t slot;   ///< Stable runner identity, distinct from a chunk index.
    std::size_t count;  ///< Runners for this range; zero in the root's unused assignment fields.
};

/// @brief Compare static assignment and amortized claims without altering scheduler code.
inline job_result run_runner(job_context& context, runner_input& runner) noexcept
{
    auto& input = *runner.input;
    const auto chunks =
        input.values.size() / input.grain + (input.values.size() % input.grain != 0);
    if (runner.mode == strategy::partitions)
    {
        const auto begin = chunks * runner.slot / runner.count;
        const auto end = chunks * (runner.slot + 1) / runner.count;
        for (auto chunk = begin; chunk < end; ++chunk)
        {
            auto result = execute_chunk(&context, input, chunk);
            if (!result.has_value())
            {
                return result;
            }
        }
    }
    else if (runner.mode == strategy::cyclic)
    {
        for (auto chunk = runner.slot; chunk < chunks; chunk += runner.count)
        {
            auto result = execute_chunk(&context, input, chunk);
            if (!result.has_value())
            {
                return result;
            }
        }
    }
    else
    {
        const std::size_t width = runner.mode == strategy::claim_8 ? 8 : 1;
        while (true)
        {
            if (context.stop_requested())
            {
                return job_result::failure(job_failure{job_errc::cancelled});
            }

            const auto begin = input.next.fetch_add(width, std::memory_order_relaxed);
            if (begin >= chunks)
            {
                break;
            }

            for (auto chunk = begin; chunk < std::min(begin + width, chunks); ++chunk)
            {
                auto result = execute_chunk(&context, input, chunk);
                if (!result.has_value())
                {
                    return result;
                }
            }
        }
    }

    return job_result::success();
}

/// @brief Preserve root/descendant joins; runners expose different diagnostic task identities.
inline job_result run_root(job_context& context, runner_input& root) noexcept
{
    auto& input = *root.input;
    if (context.stop_requested())
    {
        return job_result::failure(job_failure{job_errc::cancelled});
    }

    if (input.values.empty())
    {
        return job_result::success();
    }

    if (input.values.size() <= input.grain)
    {
        return execute_chunk(&context, input, 0);
    }

    const auto chunks =
        input.values.size() / input.grain + (input.values.size() % input.grain != 0);
    const auto count = std::min(chunks, input.workers);
    for (std::size_t slot = 0; slot < count; ++slot)
    {
        if (context.stop_requested())
        {
            return job_result::failure(job_failure{job_errc::cancelled});
        }

        auto admission = context
                             .try_spawn("range runner",
                                        runner_input{&input, root.mode, slot, count}, &run_runner)
                             .admission();
        if (!admission.has_value())
        {
            return admission;
        }
    }

    return job_result::success();
}

/// @brief Submit public chunk dispatch or an experimental runner root; sequential work bypasses it.
inline task_handle submit(const job_dispatcher& jobs, range_input& input, strategy mode)
{
    if (mode == strategy::chunks || mode == strategy::single_task)
    {
        // The supported API remains the baseline, including its labels and individual task states.
        const auto execution =
            mode == strategy::single_task ? range_execution::single_task : range_execution::chunks;
        return jobs.try_parallel_for("range", input.values, range_policy{input.grain, execution},
                                     [](job_context& context, std::span<element> values) noexcept
                                     {
                                         if (context.stop_requested())
                                         {
                                             return job_result::failure(
                                                 job_failure{job_errc::cancelled});
                                         }

                                         for (auto& value : values)
                                         {
                                             value.output = reference(value);
                                         }

                                         return job_result::success();
                                     });
    }

    return jobs.try_run("range", runner_input{&input, mode, 0, 0}, &run_root);
}
} // namespace atlas::jobs::workloads::range_detail
