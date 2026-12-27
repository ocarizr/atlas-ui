/** @file @brief Descriptive collection snapshot allocation and transaction latency probes. */
#include "allocation_census.hpp"
#include <array>
#include <atlas/mvvm/view_model.hpp>
#include <chrono>

#include <cstdio>

namespace atlas::mvvm::benchmarks
{
/// @brief Measure immutable capture costs separately from scalar allocation-free dispatch.
result<void, const char*> collection_probe(bool verify)
{
    for (const std::size_t count : {1U, 64U, 1024U, 4096U})
    {
        definition source{"collection_probe"};
        source.collections.push_back({"items", {{"count", std::int64_t{0}}}});
        for (std::size_t i = 0; i < count; ++i)
        {
            source.collections[0].items.push_back({i + 1, {std::int64_t{0}}});
        }

        const auto compiled = try_compile(source);
        if (const auto* error = compiled.error_if())
        {
            return atlas::result<void, const char*>::failure(error->message);
        }

        const auto& schema = *compiled.value_if();
        const auto slot = schema.collection("items");
        const auto field = schema.item_field(slot, "count");
        auto memory = std::make_shared<allocation_census>();
        const auto iterations = verify ? 2U : 32U;
        std::size_t allocations = 0;
        double nanoseconds = 0;
        {
            view_model model{schema, {}, memory};
            const auto retained = model.capture(slot);
            const auto item = retained.item(count - 1);
            const auto before = memory->allocations;
            const auto start = std::chrono::steady_clock::now();
            for (std::uint64_t frame = 1; frame <= iterations; ++frame)
            {
                model.begin_frame(frame);
                const std::array edits{
                    collection_edit::set(item, field, static_cast<std::int64_t>(frame))};
                model.submit(slot, edits);
                model.flush();
            }

            nanoseconds =
                std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start)
                    .count() /
                iterations;
            allocations = memory->allocations - before;
            if (model.capture(slot).integer(item, field) != iterations ||
                retained.integer(item, field) != 0 || !allocations ||
                memory->allocations != before + allocations)
            {
                return atlas::result<void, const char*>::failure(
                    "MVVM collection probe invariant failed");
            }
        }
        if (memory->live_bytes)
        {
            return atlas::result<void, const char*>::failure(
                "MVVM collection probe leaked PMR storage");
        }

        if (std::printf("{\"collection_items\":%zu,\"transaction_ns\":%.9g,"
                        "\"pmr_allocations_per_transaction\":%zu,\"pmr_peak_bytes\":%zu}\n",
                        count, nanoseconds, allocations / iterations, memory->peak_bytes) < 0)
        {
            return result<void, const char*>::failure("cannot write MVVM collection report");
        }
    }

    return result<void, const char*>::success();
}
} // namespace atlas::mvvm::benchmarks
