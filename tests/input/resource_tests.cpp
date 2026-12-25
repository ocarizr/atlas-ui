/** @file @brief Caller-owned dispatch storage, rollback and owner-thread safety. */
#include "input_test_support.hpp"
#include <algorithm>
#include <thread>

namespace atlas::input::tests
{
/// @brief Exact caller provision supports dispatch and rebinding without upstream growth.
TEST(input_resources, DispatchUsesReservedMetadataAndFailedRebindPreservesTheMap)
{
    input_limits limits{.max_actions = 2,
                        .max_contexts = 2,
                        .max_bindings = 1,
                        .max_devices = 2,
                        .max_controls = 4};
    const auto needed = input_system::storage_bytes(limits);
    std::vector<std::byte> bytes(needed, std::byte{0x5a});
    ASSERT_FALSE(bytes.empty());
    input_system rejected{limits, std::span{bytes}.first(bytes.size() - 1)};
    ASSERT_EQ(rejected.status(), input_status::storage_unavailable);
    EXPECT_TRUE(std::all_of(bytes.begin(), bytes.end(),
                            [](std::byte value)
                            {
                                return value == std::byte{0x5a};
                            }));
    input_system system{limits, bytes};
    ASSERT_EQ(system.status(), input_status::ok);
    ASSERT_EQ(system.define_action({1, "confirm"}), input_status::ok);
    const std::array map{binding{1, {device_kind::keyboard, 13}}};
    ASSERT_EQ(system.define_context({1, "ui", 0, true, activation_policy::allow_held, map}),
              input_status::ok);
    const std::array replacement{binding{1, {device_kind::keyboard, 32}},
                                 binding{1, {device_kind::keyboard, 66}}};
    EXPECT_EQ(system.rebind(1, replacement), input_status::binding_capacity);
    recorder listener;
    const std::array down{key_sample(key::enter, true)}, up{key_sample(key::enter, false)};
    ASSERT_EQ(system.dispatch(1, 0, down, listener), input_status::ok);
    ASSERT_EQ(system.dispatch(2, 0.1, up, listener), input_status::ok);
    ASSERT_EQ(listener.actions.size(), 3U);
    EXPECT_EQ(listener.actions.back().phase, action_phase::completed);
    EXPECT_EQ(system.rebind(1, std::span{replacement}.first(1)), input_status::ok);
}

/// @brief Aligned typed ranges fit even when the byte span starts at an odd address.
TEST(input_resources, borrowed_storage_releases_retained_processors)
{
    const auto count = input_system::storage_bytes();
    std::vector<std::byte> storage(count + 2, std::byte{0x5a});
    std::weak_ptr<const value_modifier> retained;
    {
        input_system system{{}, std::span{storage}.subspan(1, count)};
        ASSERT_EQ(system.status(), input_status::ok);
        auto processor = std::make_shared<normalize_modifier>();
        retained = processor;
        ASSERT_EQ(system.define_action({1, "move", value_type::axis2d, processor}),
                  input_status::ok);
        processor.reset();
        EXPECT_FALSE(retained.expired());
    }
    EXPECT_TRUE(retained.expired());
    EXPECT_EQ(storage.front(), std::byte{0x5a});
    EXPECT_EQ(storage.back(), std::byte{0x5a});
}

/// @brief Foreign-thread access rejects before touching mutable state or delivering a callback.
TEST(input_resources, ForeignDispatchAndQueueDrainFailWithoutOwnerMutation)
{
    input_system system;
    auto queue = std::make_unique<event_queue>();
    recorder listener;
    ASSERT_TRUE(queue->try_push(key_sample(key::enter, true)));
    std::jthread foreign{[&]
                         {
                             EXPECT_EQ(system.dispatch(1, 0, {}, listener),
                                       input_status::wrong_thread);
                             EXPECT_EQ(queue->drain().status, input_status::wrong_thread);
                             EXPECT_EQ(system.statistics().status, input_status::wrong_thread);
                         }};
    foreign.join();
    EXPECT_EQ(system.statistics().frame, 0);
    EXPECT_TRUE(listener.raw.empty());
    EXPECT_EQ(queue->drain().values().size(), 1U);
}
} // namespace atlas::input::tests
