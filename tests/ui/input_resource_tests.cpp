/** @file @brief Input metadata admission, bounds and allocator-failure publication guarantees. */
#include "input_test_support.hpp"
#include "resource_test_support.hpp"

namespace atlas::ui::tests
{
/// @brief Preparation allocation failure admits neither callbacks nor a new command-frame ID.
TEST_F(input_fixture, AllocationFailureBeforeAdmissionCanRetryTheSameFrame)
{
    const auto target = tree.create();
    const auto memory = std::make_shared<failing_resource>();
    input_session bounded{tree, {}, memory};
    bounded.bind(target, handler);
    tree.set_viewport({0, 0, 100, 80});
    const auto source = tree.snapshot();
    const auto geometry = layout.calculate(source);
    detail::preparation_limit quota{0};
    EXPECT_EQ(bounded.begin_frame(1, source, geometry).code, frame_errc::storage_exhausted);
    EXPECT_TRUE(handler->events.empty());
    EXPECT_EQ(bounded.statistics().frame, 0);
    quota.reset();
    bounded.begin_frame(1, source, geometry);
    bounded.process({});
    bounded.tick();
    bounded.late_tick();
    bounded.end_frame();
    tree.apply(tree.commands().seal());
    EXPECT_EQ(count(event_kind::start), 1);
}

/// @brief Invalid source/limits/registration do not consume an existing frame or handler slot.
TEST_F(input_fixture, ForeignGeometryAndBindingLimitsFailBeforeDispatch)
{
    EXPECT_EQ((input_session{tree, {.max_bindings = 0}}).initialization().code,
              frame_errc::invalid_request);
    input_session bounded{tree, {.max_bindings = 1, .max_events = 1}};
    const auto first = tree.create();
    const auto second = tree.create();
    bounded.bind(first, handler);
    EXPECT_EQ(bounded.bind(second, handler).code, frame_errc::capacity_exceeded);
    EXPECT_EQ(bounded.bind(first, handler).code, frame_errc::invalid_request);
    element_tree foreign;
    const auto wrong = foreign.snapshot();
    EXPECT_EQ(bounded.begin_frame(1, wrong, layout.calculate(wrong)).code,
              frame_errc::invalid_request);
    const auto source = tree.snapshot();
    bounded.begin_frame(1, source, layout.calculate(source));
    const std::array too_many{input_event{}, input_event{}};
    EXPECT_EQ(bounded.process(too_many).code, frame_errc::capacity_exceeded);
    EXPECT_EQ(count(event_kind::process_input), 0);
    bounded.process({});
    bounded.tick();
    bounded.late_tick();
    bounded.end_frame();
    tree.apply(tree.commands().seal());
}

/// @brief An impossible registration can be retired after preflight without consuming a frame.
TEST_F(input_fixture, RetiringAnOverDeepUnstartedTargetAllowsBoundaryRecovery)
{
    const auto parent = tree.create();
    const auto child = tree.create(parent);
    input_session shallow{tree, {.max_route_depth = 1}};
    shallow.bind(child, handler);
    const auto source = tree.snapshot();
    const auto geometry = layout.calculate(source);
    EXPECT_EQ(shallow.begin_frame(1, source, geometry).code, frame_errc::capacity_exceeded);
    EXPECT_TRUE(handler->events.empty());
    shallow.unbind(child);
    EXPECT_TRUE(shallow.begin_frame(1, source, geometry));
    EXPECT_EQ(shallow.statistics().frame, 1);
    shallow.process({});
    shallow.tick();
    shallow.late_tick();
    shallow.end_frame();
    tree.apply(tree.commands().seal());
}

/// @brief Callback work is bounded even when lifecycle dispatch exhausts admission immediately.
TEST_F(input_fixture, CallbackBudgetLatchesFailureWithoutExtraCallbackAttempts)
{
    input_session bounded{tree, {.max_callbacks = 1}};
    bounded.bind(tree.create(), handler);
    const auto source = tree.snapshot();
    EXPECT_EQ(bounded.begin_frame(1, source, layout.calculate(source)).code,
              frame_errc::capacity_exceeded);
    EXPECT_EQ(bounded.statistics().callbacks, 1);
    EXPECT_EQ(handler->events.size(), 1);
    EXPECT_TRUE(bounded.statistics().failed);
    EXPECT_EQ(bounded.process({}).code, frame_errc::invalid_state);
}
} // namespace atlas::ui::tests
