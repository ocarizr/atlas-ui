/** @file @brief Owner ingress, admission rollback and observer failure boundaries. */
#include "input_test_support.hpp"
#include <limits>

namespace atlas::input::tests
{
/// @brief Native ingress can acquire a source without unwinding or aliasing an existing queue.
TEST(input_ingress, checked_source_has_distinct_identity)
{
    static_assert(noexcept(event_queue{}));
    const auto first = std::make_unique<event_queue>();
    const auto checked = std::make_unique<event_queue>();
    ASSERT_NE(checked->source(), 0U);
    EXPECT_NE(first->source(), checked->source());
    ASSERT_TRUE(checked->try_push(key_sample(key::a, true)));
    const auto batch = checked->drain();
    ASSERT_EQ(batch.count, 1U);
    EXPECT_EQ(batch.events[0].source, checked->source());
}

/// @brief Overflow is explicit and publication never waits for a consumer.
TEST(input_ingress, OverflowResetsTheSourceAndForeignPublicationDoesNotMutateIt)
{
    auto queue = std::make_unique<event_queue>();
    std::jthread foreign{[&]
                         {
                             EXPECT_FALSE(queue->try_push(key_sample(key::a, true)));
                         }};
    foreign.join();
    EXPECT_TRUE(queue->drain().values().empty());
    for (unsigned i = 0; i < 256; ++i)
    {
        EXPECT_TRUE(queue->try_push(key_sample(key::a, true)));
    }

    EXPECT_FALSE(queue->try_push(key_sample(key::a, false)));
    const auto batch = queue->drain();
    EXPECT_TRUE(batch.overflow);
    ASSERT_EQ(batch.values().size(), 1);
    EXPECT_EQ(batch.values()[0].kind, event_kind::source_reset);
    EXPECT_EQ(batch.values()[0].source, queue->source());
    EXPECT_TRUE(queue->try_push(key_sample(key::a, false)));
}

/// @brief Metadata overflow is rejected before raw callbacks or frame consumption.
TEST(input_failures, WholeBatchCapacityFailureCanRetryTheSameFrame)
{
    input_system system{{.max_controls = 1}};
    recorder listener;
    const std::array invalid{key_sample(key::a, true), key_sample(key::b, true)};
    EXPECT_EQ(system.dispatch(1, 0, invalid, listener), input_status::control_capacity);
    EXPECT_TRUE(listener.raw.empty());
    EXPECT_EQ(system.statistics().frame, 0);
    const std::array valid{key_sample(key::a, true)};
    EXPECT_EQ(system.dispatch(1, 0, valid, listener), input_status::ok);
}

/// @brief Client failure latches processing and a reset cannot retain an old press.
TEST(input_failures, HandlerFailureRequiresExplicitNeutralRecovery)
{
    input_system system;
    ASSERT_EQ(system.define_action({1, "confirm"}), input_status::ok);
    const std::array map{binding{1, {device_kind::keyboard, 13}}};
    ASSERT_EQ(system.define_context({1, "ui", 0, true, activation_policy::require_neutral, map}),
              input_status::ok);
    recorder listener;
    listener.action = [](const auto&)
    {
        return input_status::listener_failure;
    };
    const std::array down{key_sample(key::enter, true)};
    EXPECT_EQ(system.dispatch(1, 0, down, listener), input_status::listener_failure);
    EXPECT_TRUE(system.statistics().failed);
    EXPECT_EQ(system.dispatch(2, 0.1, {}, listener), input_status::reset_required);
    EXPECT_EQ(system.statistics().status, input_status::listener_failure);
    ASSERT_EQ(system.reset(), input_status::ok);
    EXPECT_EQ(system.statistics().status, input_status::ok);
    listener.action = {};
    listener.actions.clear();
    EXPECT_EQ(system.dispatch(2, 0.1, {}, listener), input_status::ok);
    EXPECT_TRUE(listener.actions.empty());
}

/// @brief Raw delivery failure stops processing and releases the borrowed listener.
TEST(input_failures, raw_refusal_stops_before_action_delivery)
{
    input_system system;
    recorder listener;
    listener.raw_status = input_status::listener_failure;
    const std::array packets{key_sample(key::a, true), key_sample(key::b, true)};
    EXPECT_EQ(system.dispatch(1, 0, packets, listener), input_status::listener_failure);
    EXPECT_EQ(listener.raw.size(), 1U);
    EXPECT_TRUE(listener.actions.empty());
    EXPECT_TRUE(system.statistics().failed);
    ASSERT_EQ(system.reset(), input_status::ok);
    recorder other;
    EXPECT_EQ(system.dispatch(2, 0, packets, other), input_status::ok);
    EXPECT_EQ(other.raw.size(), 2U);
}

/// @brief A nonrepresentable control contribution never publishes a partial phase.
TEST(input_failures, modifier_overflow_latches_failure)
{
    input_system system;
    ASSERT_EQ(system.define_action({1, "axis", value_type::axis1d}), input_status::ok);
    const std::array map{binding{
        1, {device_kind::keyboard, 13}, std::make_shared<scale_modifier>(input_value{2, 1})}};
    ASSERT_EQ(system.define_context({1, "ui", 0, true, activation_policy::allow_held, map}),
              input_status::ok);
    auto packet = key_sample(key::enter, true);
    packet.value.x = std::numeric_limits<float>::max();
    recorder listener;
    EXPECT_EQ(system.dispatch(1, 0, {&packet, 1}, listener), input_status::processor_failure);
    EXPECT_TRUE(system.statistics().failed);
    EXPECT_TRUE(listener.actions.empty());
}
} // namespace atlas::input::tests
