/** @file @brief Descriptive collection snapshot allocation and transaction latency probes. */
#include "counting_resource.hpp"
#include <array>
#include <atlas/mvvm/view_model.hpp>
#include <chrono>
#include <iostream>
#include <stdexcept>

namespace atlas::mvvm::benchmarks
{
/// @brief Measure immutable capture costs separately from scalar allocation-free dispatch.
void collection_probe(bool verify)
{
    for (const std::size_t count : {1U, 64U, 1024U, 4096U})
    {
        definition source{"collection_probe"};
        source.collections.push_back({"items", {{"count", std::int64_t{0}}}});
        for (std::size_t i = 0; i < count; ++i)
        {
            source.collections[0].items.push_back({i + 1, {std::int64_t{0}}});
        }

        const auto schema = compile(source);
        const auto slot = schema.collection("items");
        const auto field = schema.item_field(slot, "count");
        auto memory = std::make_shared<counting_resource>();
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
            memory->reject = true;
            if (model.capture(slot).integer(item, field) != iterations ||
                retained.integer(item, field) != 0 || !allocations)
            {
                throw std::runtime_error("MVVM collection probe invariant failed");
            }
        }
        if (memory->live_bytes)
        {
            throw std::runtime_error("MVVM collection probe leaked PMR storage");
        }

        std::cout << "{\"collection_items\":" << count << ",\"transaction_ns\":" << nanoseconds
                  << ",\"pmr_allocations_per_transaction\":" << allocations / iterations
                  << ",\"pmr_peak_bytes\":" << memory->peak_bytes << "}\n";
    }
}
} // namespace atlas::mvvm::benchmarks
