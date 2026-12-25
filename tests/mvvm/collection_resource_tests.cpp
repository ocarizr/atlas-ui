/** @file @brief Snapshot admission bounds and deterministic allocation failure cleanup. */
#include "counting_resource.hpp"
#include <atlas/mvvm/view_model.hpp>
#include <gtest/gtest.h>
#include <limits>
#include <optional>

namespace atlas::mvvm::tests
{
namespace
{
/// @brief Refuse successive logical reservations while measuring actual PMR lifetime.
struct storage_budget
{
    std::size_t remaining = std::numeric_limits<std::size_t>::max(); ///< Admitted requests left.

    /// @brief Reject a reservation before granting new capacity.
    bool admit(std::size_t)
    {
        if (!remaining)
        {
            return false;
        }

        --remaining;
        return true;
    }
};

/// @brief One text record exercises candidate copies and retained captures.
definition data()
{
    definition source{"inventory"};
    source.collections.push_back(
        {"items", {{"title", std::string{}}}, {{1, {std::string{"book"}}}}});
    return source;
}
} // namespace

/// @brief Each candidate reservation can fail without leaking or disturbing earlier work.
TEST(mvvm_collection_resources, RejectedReservationsPreserveStateAndPriorQueue)
{
    const auto schema = compile(data());
    const auto slot = schema.collection("items");
    const auto title = schema.item_field(slot, "title");
    std::size_t failures = 0;
    bool succeeded = false;
    for (std::size_t allowance = 0; allowance < 64; ++allowance)
    {
        auto memory = std::make_shared<benchmarks::counting_resource>();
        storage_budget budget;
        {
            view_model model{schema,
                             {.admit_storage =
                                  [&budget](std::size_t bytes)
                              {
                                  return budget.admit(bytes);
                              }},
                             memory};
            const auto item = model.capture(slot).item(0);
            model.begin_frame(1);
            const std::vector earlier{collection_edit::set(item, title, std::string{"earlier"})};
            model.submit(slot, earlier);
            const auto baseline = memory->live_bytes;
            budget.remaining = allowance;
            const std::vector edits{collection_edit::insert(1, {2, {std::string(256, 'x')}}),
                                    collection_edit::set(item, title, std::string{"changed"})};
            if (model.submit(slot, edits))
            {
                succeeded = true;
                model.reset();
            }
            else
            {
                ++failures;
                EXPECT_EQ(model.inspect().commands, 1);
                EXPECT_EQ(memory->live_bytes, baseline);
                model.flush();
                EXPECT_EQ(model.capture(slot).text(item, title), "earlier");
                EXPECT_EQ(model.capture(slot).size(), 1);
            }
        }
        EXPECT_EQ(memory->live_bytes, 0);
        if (succeeded)
        {
            break;
        }
    }

    EXPECT_TRUE(succeeded);
    EXPECT_GT(failures, 3);
}

/// @brief Every partial model/snapshot construction failure releases all acquired PMR storage.
TEST(mvvm_collection_resources, InitialSnapshotConstructionFailuresDoNotLeak)
{
    const auto schema = compile(data());
    bool succeeded = false;
    std::size_t failures = 0;
    for (std::size_t allowance = 0; allowance < 128; ++allowance)
    {
        auto memory = std::make_shared<benchmarks::counting_resource>();
        storage_budget budget;
        budget.remaining = allowance;
        {
            view_model model{schema,
                             {.admit_storage =
                                  [&budget](std::size_t bytes)
                              {
                                  return budget.admit(bytes);
                              }},
                             memory};
            if (model.valid())
            {
                EXPECT_EQ(model.capture(schema.collection("items")).size(), 1);
                succeeded = true;
            }
            else
            {
                ++failures;
            }
        }
        EXPECT_EQ(memory->live_bytes, 0);
        if (succeeded)
        {
            break;
        }
    }

    EXPECT_TRUE(succeeded);
    EXPECT_GT(failures, 3);
}

/// @brief Captured storage keeps its allocator alive and releases it after the last capture.
TEST(mvvm_collection_resources, RetainedCaptureOwnsAllocatorBeyondModelDestruction)
{
    auto memory = std::make_shared<benchmarks::counting_resource>();
    const auto schema = compile(data());
    const auto slot = schema.collection("items");
    std::optional<collection_view> retained;
    {
        view_model model{schema, {}, memory};
        retained = model.capture(slot);
    }
    EXPECT_GT(memory->live_bytes, 0);
    EXPECT_EQ(retained->size(), 1);
    retained.reset();
    EXPECT_EQ(memory->live_bytes, 0);
}

/// @brief Command, argument, payload and item budgets reject admission atomically.
TEST(mvvm_collection_resources, FrameAndSnapshotBoundsRejectWithoutSideEffects)
{
    const auto schema = compile(data(), {.max_collection_items = 1});
    const auto slot = schema.collection("items");
    const auto title = schema.item_field(slot, "title");
    view_model model{schema, {.max_commands = 1, .max_arguments = 1, .max_payload_bytes = 3}};
    const auto item = model.capture(slot).item(0);
    model.begin_frame(1);
    const std::vector insert{collection_edit::insert(1, {2, {std::string{"x"}}})};
    EXPECT_FALSE(model.submit(slot, insert));
    const std::vector long_text{collection_edit::set(item, title, std::string{"long"})};
    EXPECT_FALSE(model.submit(slot, long_text));
    const std::vector many{collection_edit::remove(item), collection_edit::remove(item)};
    EXPECT_FALSE(model.submit(slot, many));
    const std::vector valid{collection_edit::set(item, title, std::string{"new"})};
    model.submit(slot, valid);
    EXPECT_FALSE(model.submit(slot, valid));
    EXPECT_EQ(model.inspect().commands, 1);
    model.flush();
    EXPECT_EQ(model.capture(slot).text(item, title), "new");
    view_model no_arguments{schema, {.max_arguments = 1}};
    no_arguments.begin_frame(1);
    const auto own_item = no_arguments.capture(slot).item(0);
    const std::vector excessive{collection_edit::set(own_item, title, std::string{"a"}),
                                collection_edit::set(own_item, title, std::string{"b"})};
    EXPECT_FALSE(no_arguments.submit(slot, excessive));
    EXPECT_EQ(no_arguments.inspect().commands, 0);
}
} // namespace atlas::mvvm::tests
