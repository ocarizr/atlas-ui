/** @file @brief Processor policy, admission boundaries and isolated source routing. */
#include "input_test_support.hpp"
#include <limits>

namespace atlas::input::tests
{
/// @brief Invalid policy is rejected before entering a live action map.
TEST(input_policy, RejectsInvalidConfigurationAndProcessorPolicy)
{
    input_system system;
    EXPECT_EQ(system.define_action({0, "invalid"}), input_status::invalid_action);
    EXPECT_EQ(system.define_action(
                  {1, "waiting", value_type::button, {}, std::make_shared<hold_trigger>(0)}),
              input_status::invalid_action);
    ASSERT_EQ(system.define_action({1, "confirm"}), input_status::ok);
    EXPECT_EQ(system.define_action({1, "duplicate"}), input_status::invalid_action);
    const std::array unknown{binding{2, {device_kind::keyboard, 13}}};
    EXPECT_EQ(system.define_context({1, "bad", 0, true, activation_policy::allow_held, unknown}),
              input_status::unknown_action);
    const std::array invalid{
        binding{1, {device_kind::keyboard, 13}, std::make_shared<deadzone_modifier>(1.0F)}};
    EXPECT_EQ(system.define_context({1, "bad", 0, true, activation_policy::allow_held, invalid}),
              input_status::invalid_binding);
    EXPECT_EQ(system.request_context(1, true), input_status::unknown_context);
    EXPECT_FALSE(deadzone_modifier(1).valid());
    EXPECT_FALSE(hold_trigger(0).valid());
    EXPECT_FALSE(tap_trigger(-1).valid());
    EXPECT_FALSE(modifier_chain({nullptr}).valid());
}

/// @brief Invalid limits never admit a frame or create mutable mappings.
TEST(input_policy, invalid_limits_do_not_start_mapper)
{
    input_system system{{.max_actions = 0}};
    EXPECT_EQ(system.status(), input_status::invalid_limits);
    recorder listener;
    EXPECT_EQ(system.dispatch(1, 0, {}, listener), input_status::invalid_limits);
    EXPECT_EQ(system.define_action({1, "ignored"}), input_status::invalid_limits);
    EXPECT_TRUE(listener.raw.empty());
}

/// @brief Radial deadzone preserves direction and normalization limits diagonal magnitude.
TEST(input_policy, ComposesFiniteModifiersInDeclaredOrder)
{
    const modifier_chain chain{{std::make_shared<deadzone_modifier>(0.25F),
                                std::make_shared<scale_modifier>(input_value{2, 2}),
                                std::make_shared<normalize_modifier>()}};
    EXPECT_EQ(chain.apply({0.1F, 0}), input_value{});
    EXPECT_NEAR(chain.apply({0.5F, 0}).value_or(input_value{}).x, 2.F / 3, 0.00001F);
    const auto diagonal = chain.apply({1, 1}).value_or(input_value{});
    EXPECT_NEAR(diagonal.x, 0.70710678F, 0.00001F);
    EXPECT_NEAR(diagonal.y, 0.70710678F, 0.00001F);
}

/// @brief Device/source selectors prevent a second window or instance activating a map.
TEST(input_policy, FiltersSourcesAndDevicesWithoutLosingOtherHeldInstances)
{
    input_system system;
    ASSERT_EQ(system.define_action({1, "confirm"}), input_status::ok);
    const std::array map{binding{1, {device_kind::gamepad, 1}, {}, true, 7, 4}};
    ASSERT_EQ(system.define_context({1, "player", 0, true, activation_policy::allow_held, map}),
              input_status::ok);
    recorder listener;
    const std::array other{
        event{event_kind::control_changed, {8, device_kind::gamepad}, 1, {1, 0}, 4},
        event{event_kind::control_changed, {7, device_kind::gamepad}, 1, {1, 0}, 5}};
    ASSERT_EQ(system.dispatch(1, 0, other, listener), input_status::ok);
    EXPECT_TRUE(listener.actions.empty());
    const std::array own{
        event{event_kind::control_changed, {7, device_kind::gamepad}, 1, {1, 0}, 4}};
    ASSERT_EQ(system.dispatch(2, 0.1, own, listener), input_status::ok);
    ASSERT_EQ(listener.actions.size(), 2);
    const std::array gone{
        event{event_kind::device_disconnected, {8, device_kind::gamepad}, 0, {}, 4}};
    ASSERT_EQ(system.dispatch(3, 0.2, gone, listener), input_status::ok);
    EXPECT_EQ(listener.actions.size(), 2);
}

/// @brief Whole-batch syntax rejection preserves the frame and suppresses all callbacks.
TEST(input_policy, InvalidCoordinatesAndTimeRejectBeforePublication)
{
    input_system system;
    recorder listener;
    auto invalid = key_sample(key::a, true);
    invalid.position.x = std::numeric_limits<float>::infinity();
    const std::array packets{key_sample(key::b, true), invalid};
    EXPECT_EQ(system.dispatch(1, 0, packets, listener), input_status::invalid_event);
    EXPECT_TRUE(listener.raw.empty());
    EXPECT_EQ(system.statistics().frame, 0);
    ASSERT_EQ(system.dispatch(1, 1, {}, listener), input_status::ok);
    EXPECT_EQ(system.dispatch(2, 0, {}, listener), input_status::invalid_frame);
    EXPECT_EQ(system.dispatch(1, 1, {}, listener), input_status::invalid_frame);
}

/// @brief Exercise both a missing start slot and a missing completion slot.
class input_budget : public ::testing::TestWithParam<std::size_t>
{
};

/// @brief Delivery limits latch failure without exposing a prefix of the action phases.
TEST_P(input_budget, CallbackBudgetRequiresExplicitRecovery)
{
    input_system system{{.max_callbacks = GetParam()}};
    ASSERT_EQ(system.define_action({1, "confirm"}), input_status::ok);
    const std::array map{binding{1, {device_kind::keyboard, 13}}};
    ASSERT_EQ(system.define_context({1, "ui", 0, true, activation_policy::allow_held, map}),
              input_status::ok);
    recorder listener;
    const std::array down{key_sample(key::enter, true)};
    EXPECT_EQ(system.dispatch(1, 0, down, listener), input_status::callback_capacity);
    EXPECT_TRUE(system.statistics().failed);
    EXPECT_TRUE(listener.actions.empty());
    EXPECT_EQ(system.statistics().callbacks, 1U);
    ASSERT_EQ(system.reset(), input_status::ok);
    EXPECT_EQ(system.dispatch(2, 0.1, {}, listener), input_status::ok);
}

INSTANTIATE_TEST_SUITE_P(phase_boundary, input_budget, ::testing::Values(1U, 2U));

/// @brief The listener cannot change the mapping while consuming the admitted group.
TEST(input_policy, StructuralCallbackReentryFails)
{
    recorder listener;
    const std::array map{binding{1, {device_kind::keyboard, 13}}};
    const std::array down{key_sample(key::enter, true)};
    input_system other;
    ASSERT_EQ(other.define_action({1, "confirm"}), input_status::ok);
    ASSERT_EQ(other.define_context({1, "ui", 0, true, activation_policy::allow_held, map}),
              input_status::ok);
    listener.action = [&](const auto&)
    {
        return other.define_action({2, "forbidden"});
    };
    EXPECT_EQ(other.dispatch(1, 0, down, listener), input_status::reentrant);
    EXPECT_TRUE(other.statistics().failed);
}
} // namespace atlas::input::tests
