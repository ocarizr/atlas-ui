/**
 * @file
 * @brief Seeded map/fold/ordered-merge workloads for generic scheduler validation.
 */

#include "phased_workload.hpp"
#include <limits>

#include <algorithm>
#include <memory_resource>

namespace atlas::jobs::workloads
{
namespace
{
/// @brief Fixed ordered-fold multiplier for the reproducible unsigned checksum.
constexpr std::uint64_t multiplier = 0x100000001b3ULL;

/// @brief Explicit transform iteration count, avoiding accidental interchange with item values.
struct round_count
{
    /// @brief Current numeric observation or explicit scenario/workload value, according to its
    /// enclosing type.
    std::size_t value;
};

/// @brief Compute the deterministic per-item work used by the synthetic reference workload.
std::uint64_t transform(std::uint64_t value, round_count rounds)
{
    for (std::size_t round = 0; round < rounds.value; ++round)
    {
        value += 0x9e3779b97f4a7c15ULL;
        value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
        value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
        value ^= value >> 31;
    }

    return value;
}

/// @brief Compute the ordered-fold multiplier needed to combine partial hashes deterministically.
std::uint64_t power(std::size_t exponent)
{
    std::uint64_t result = 1;
    auto base = multiplier;
    while (exponent != 0)
    {
        if ((exponent & 1U) != 0)
        {
            result *= base;
        }

        base *= base;
        exponent >>= 1;
    }

    return result;
}

/// @brief Visit one disjoint input span, recomputing dirty elements and counting all visited
/// elements.
job_result map_chunk(job_context&, std::span<work_item> items) noexcept
{
    auto& state = *items.front().owner;
    if (state.phase.load() != 1)
    {
        return job_result::failure(job_failure{job_errc::callback_failed, 1});
    }

    std::size_t computed = 0;
    for (auto& item : items)
    {
        if (item.index == state.config.fail_index)
        {
            return job_result::failure(job_failure{job_errc::callback_failed, 2});
        }

        if (item.dirty)
        {
            item.output = transform(item.input, {state.config.rounds});
            ++computed;
        }
    }

    state.computed.fetch_add(computed);
    state.mapped.fetch_add(items.size());
    return job_result::success();
}

/// @brief Advance the batch into its map phase and dispatch disjoint chunks; only dirty elements
/// are transformed inside each chunk.
job_result map_stage(job_context& context, std::shared_ptr<workload_state>& state) noexcept
{
    int initial = 0;
    if (!state->phase.compare_exchange_strong(initial, 1))
    {
        return job_result::failure(job_failure{job_errc::callback_failed, 3});
    }

    return context
        .try_parallel_for("map range", std::span{state->items}, state->config.grain, map_chunk)
        .admission();
}

/// @brief Owned/borrowed state required by one scratch-backed range-fold stage.
struct fold_input
{
    /// @brief Borrowed immutable mapped items; the parent workload scope pins their storage.
    std::span<const work_item> items;
    /// @brief Borrowed destination partial result pinned by the parent workload scope.
    partial_result* output;
};

/// @brief Compute a scratch-backed partial hash for one deterministic range.
job_result fold_chunk(job_context& context, fold_input& data) noexcept
{
    auto access =
        context.try_access({read_access(data.items), write_access(std::span{data.output, 1})});
    if (const auto* error = access.error_if())
    {
        return job_result::failure(*error);
    }

    auto* scratch = context.try_scratch();
    if (!scratch ||
        data.items.size() > std::numeric_limits<std::size_t>::max() / sizeof(std::uint64_t))
    {
        return job_result::failure(job_failure{job_errc::storage_exhausted});
    }

    auto* values = static_cast<std::uint64_t*>(
        scratch->try_allocate(data.items.size() * sizeof(std::uint64_t), alignof(std::uint64_t)));
    if (!values)
    {
        return job_result::failure(job_failure{job_errc::storage_exhausted});
    }

    const std::span temporary{values, data.items.size()};
    for (std::size_t index = 0; index < temporary.size(); ++index)
    {
        std::construct_at(&temporary[index], data.items[index].output);
    }

    std::uint64_t hash = 0;
    for (const auto value : temporary)
    {
        hash = hash * multiplier + value;
    }

    *data.output = {hash, temporary.size()};
    data.items.front().owner->folded.fetch_add(data.items.size());
    return job_result::success();
}

/// @brief Schedule partial folding after mapping has completed.
job_result fold_stage(job_context& context, std::shared_ptr<workload_state>& state) noexcept
{
    if (state->mapped.load() != state->items.size())
    {
        return job_result::failure(job_failure{job_errc::callback_failed, 4});
    }

    state->phase.store(2);
    const std::span<const work_item> items{state->items};
    for (std::size_t index = 0; index < state->partials.size(); ++index)
    {
        const auto start = index * state->config.grain;
        const auto count = std::min(state->config.grain, items.size() - start);
        auto admitted =
            context
                .try_spawn("fold [" + std::to_string(index) + "]",
                           fold_input{items.subspan(start, count), &state->partials[index]},
                           fold_chunk)
                .admission();
        if (!admitted.has_value())
        {
            return admitted;
        }
    }

    return job_result::success();
}

/// @brief Merge partial results in stable range order and publish the final checksum.
job_result merge_stage(job_context&, std::shared_ptr<workload_state>& state) noexcept
{
    if (state->folded.load() != state->items.size())
    {
        return job_result::failure(job_failure{job_errc::callback_failed, 5});
    }

    for (const auto& partial : state->partials)
    {
        state->checksum = state->checksum * power(partial.length) + partial.hash;
    }

    state->phase.store(3);
    return job_result::success();
}
} // namespace

/// @brief Build a reproducible seeded input snapshot and incremental cache state.
std::shared_ptr<workload_state> prepare_workload(workload_config config)
{
    if (config.grain == 0 || config.rounds == 0)
    {
        return {};
    }

    auto state = std::make_shared<workload_state>();
    state->config = config;
    state->items.reserve(config.size);
    for (std::size_t index = 0; index < config.size; ++index)
    {
        auto input = transform(config.seed + index, {1});
        const auto cached = config.dirty_stride == 1 ? 0 : transform(input, {config.rounds});
        const bool dirty = config.dirty_stride != 0 && index % config.dirty_stride == 0;
        if (config.dirty_stride > 1 && dirty)
        {
            input ^= 0x9e3779b97f4a7c15ULL;
        }

        state->items.push_back({input, cached, state.get(), index, dirty});
    }

    state->partials.resize(config.size == 0 ? 0 : 1 + (config.size - 1) / config.grain);
    return state;
}

/// @brief Compute the sequential oracle for the same snapshot, rounds and ordering.
std::uint64_t sequential_reference(const workload_state& state)
{
    std::uint64_t hash = 0;
    for (const auto& item : state.items)
    {
        hash = hash * multiplier + transform(item.input, {state.config.rounds});
    }

    return hash;
}

/// @brief Compose map/fold/ordered-merge phases through the generic direct dispatch API.
workload_run submit_workload(const job_dispatcher& jobs,
                             const std::shared_ptr<workload_state>& state)
{
    if (!state)
    {
        return {};
    }

    auto map = jobs.try_run(job_label{"map", "map"}, state, map_stage);
    if (!map.admission().has_value())
    {
        return {map, map, map};
    }

    auto fold = jobs.try_after(map, job_label{"fold", "fold"}, state, fold_stage);
    if (!fold.admission().has_value())
    {
        (void)map.wait_result();
        return {map, fold, fold};
    }

    auto merge = jobs.try_after(fold, job_label{"merge", "merge"}, state, merge_stage);
    if (!merge.admission().has_value())
    {
        (void)fold.wait_result();
    }

    return {std::move(map), std::move(fold), std::move(merge)};
}
} // namespace atlas::jobs::workloads
