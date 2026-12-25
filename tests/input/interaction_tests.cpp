/** @file @brief Hold/tap timing and reset/disconnection cancellation use a caller replay clock. */
#include "input_test_support.hpp"

namespace atlas::input::tests
{
/// @brief Timed interactions advance on empty dispatch without blocking for a deadline.
TEST(input_interactions, HoldPerformsOnceAtTheDeadlineThenCompletesOnRelease)
{
    input_system system;
    ASSERT_EQ(system.define_action(
                  {1, "hold", value_type::button, {}, std::make_shared<hold_trigger>(0.5)}),
              input_status::ok);
    const std::array map{binding{1, {device_kind::keyboard, 13}}};
    ASSERT_EQ(system.define_context({1, "ui", 0, true, activation_policy::require_neutral, map}),
              input_status::ok);
    recorder listener;
    const std::array down{key_sample(key::enter, true)};
    ASSERT_EQ(system.dispatch(1, 0, down, listener), input_status::ok);
    ASSERT_EQ(system.dispatch(2, 0.25, {}, listener), input_status::ok);
    ASSERT_EQ(system.dispatch(3, 0.5, {}, listener), input_status::ok);
    ASSERT_EQ(system.dispatch(4, 0.75, {}, listener), input_status::ok);
    const std::array up{key_sample(key::enter, false)};
    ASSERT_EQ(system.dispatch(5, 1, up, listener), input_status::ok);
    EXPECT_EQ(phases(listener),
              (std::vector{action_phase::started, action_phase::ongoing, action_phase::ongoing,
                           action_phase::performed, action_phase::completed}));
}

/// @brief A short tap performs on release; an expired tap cancels once until neutral.
TEST(input_interactions, TapDistinguishesReleaseFromTimeout)
{
    input_system system;
    ASSERT_EQ(system.define_action(
                  {1, "tap", value_type::button, {}, std::make_shared<tap_trigger>(0.3)}),
              input_status::ok);
    const std::array map{binding{1, {device_kind::keyboard, 13}}};
    ASSERT_EQ(system.define_context({1, "ui", 0, true, activation_policy::require_neutral, map}),
              input_status::ok);
    recorder listener;
    const std::array down{key_sample(key::enter, true)}, up{key_sample(key::enter, false)};
    ASSERT_EQ(system.dispatch(1, 0, down, listener), input_status::ok);
    ASSERT_EQ(system.dispatch(2, 0.2, up, listener), input_status::ok);
    EXPECT_EQ(listener.actions[2].phase, action_phase::performed);
    EXPECT_EQ(listener.actions.back().phase, action_phase::completed);
    ASSERT_EQ(system.dispatch(3, 1, down, listener), input_status::ok);
    ASSERT_EQ(system.dispatch(4, 1.5, {}, listener), input_status::ok);
    const auto count = listener.actions.size();
    EXPECT_EQ(listener.actions.back().phase, action_phase::cancelled);
    ASSERT_EQ(system.dispatch(5, 1.6, up, listener), input_status::ok);
    EXPECT_EQ(listener.actions.size(), count);
}

/// @brief Source loss and gamepad removal cancel rather than completing a normal release.
TEST(input_interactions, DisconnectAndSourceResetClearLatchedControls)
{
    input_system system;
    ASSERT_EQ(system.define_action({1, "confirm"}), input_status::ok);
    const std::array map{binding{1, {device_kind::gamepad, 1}}};
    ASSERT_EQ(system.define_context({1, "ui", 0, true, activation_policy::require_neutral, map}),
              input_status::ok);
    recorder listener;
    const std::array down{
        event{event_kind::control_changed, {7, device_kind::gamepad}, 1, {1, 0}, 4}};
    ASSERT_EQ(system.dispatch(1, 0, down, listener), input_status::ok);
    const std::array gone{
        event{event_kind::device_disconnected, {7, device_kind::gamepad}, 0, {}, 4}};
    ASSERT_EQ(system.dispatch(2, 0.1, gone, listener), input_status::ok);
    EXPECT_EQ(listener.actions.back().phase, action_phase::cancelled);
    ASSERT_EQ(system.dispatch(3, 0.2, down, listener), input_status::ok);
    const std::array reset{event{event_kind::source_reset, {}, 0, {}, 4}};
    ASSERT_EQ(system.dispatch(4, 0.3, reset, listener), input_status::ok);
    EXPECT_EQ(listener.actions.back().phase, action_phase::cancelled);
    const auto count = listener.actions.size();
    ASSERT_EQ(system.dispatch(5, 0.4, {}, listener), input_status::ok);
    EXPECT_EQ(listener.actions.size(), count);
}
} // namespace atlas::input::tests
