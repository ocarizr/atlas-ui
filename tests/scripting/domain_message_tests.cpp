/** @file @brief Cross-domain traffic carries only owned scalars and explicit frame identities. */
#include <atlas/scripting/domain.hpp>
#include <gtest/gtest.h>

namespace atlas::scripting::tests
{
/// @brief Preflight every enabled instance before issuing work from a healthy prefix.
TEST(script_domain_messages, RejectionKeepsEarlierWorkAvailable)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("hud", model));
    ASSERT_TRUE(ui.register_source({"main", 1, "@main.lua",
                                    "return {tick=function() model.request('compute') end,"
                                    "broken=function() error('diagnostic marker') end}"}));
    const auto first = ui.create({"main", "hud"});
    ASSERT_NE(first.sequence, 0U);
    const auto second = ui.create({"main", "hud"});
    ASSERT_NE(second.sequence, 0U);
    model->begin_frame(1);
    ASSERT_TRUE(ui.try_begin_frame(1).has_value());
    ASSERT_TRUE(ui.try_call(first, "tick").has_value());
    const auto failed = ui.try_call(second, "broken");
    ASSERT_NE(failed.error_if(), nullptr);
    EXPECT_NE(failed.error_if()->message().find("diagnostic marker"), std::string_view::npos);
    EXPECT_FALSE(ui.try_take_requests().has_value());
    ASSERT_TRUE(ui.remove(second));
    const auto pending = ui.try_take_requests();
    ASSERT_NE(pending.value_if(), nullptr);
    EXPECT_EQ(pending.value_if()->size(), 1);
    EXPECT_TRUE(ui.try_deliver_results().has_value());
    EXPECT_TRUE(ui.try_synchronize().has_value());
}

/// @brief Typed ingress is exactly sequenced within one frame and revalidates target generation.
TEST(script_domain_messages, DropsRetiredTargetsAndRejectsReplayOrFrameLeakage)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("hud", model));
    ASSERT_TRUE(ui.try_register_source({"main", 1, "@main.lua",
                                        "local value=0; return {receive=function(v)value=v "
                                        "end,read=function()return value end}"})
                    .has_value());
    EXPECT_FALSE(ui.try_register_source({"main", 1, "@duplicate.lua", "return {}"}).has_value());
    auto old = ui.create({"main", "hud"});
    ASSERT_NE(old.sequence, 0U);
    model->begin_frame(1);
    ASSERT_TRUE(ui.try_begin_frame(1).has_value());
    ASSERT_TRUE(ui.enqueue({old, 1, 1, "receive", {std::int64_t{7}}}).has_value());
    const auto replay = ui.enqueue({old, 1, 1, "receive", {std::int64_t{99}}});
    ASSERT_NE(replay.error_if(), nullptr);
    EXPECT_EQ(*replay.error_if(), message_error::sequence);
    const auto foreign = ui.enqueue({old, 2, 2, "receive", {std::int64_t{99}}});
    ASSERT_NE(foreign.error_if(), nullptr);
    EXPECT_EQ(*foreign.error_if(), message_error::frame);
    auto current = ui.reload(old);
    ASSERT_NE(current.sequence, 0U);
    ASSERT_TRUE(ui.deliver_messages());
    const auto reply_1 = ui.try_call(current, "read");
    ASSERT_TRUE(reply_1.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_1.value_if()).at(0)), 0);
    const auto stale = ui.enqueue({old, 2, 1, "receive", {std::int64_t{99}}});
    ASSERT_NE(stale.error_if(), nullptr);
    EXPECT_EQ(*stale.error_if(), message_error::destination);
    ASSERT_TRUE(ui.enqueue({current, 2, 1, "receive", {std::int64_t{9}}}).has_value());
    EXPECT_FALSE(ui.try_begin_frame(2).has_value());
    ASSERT_TRUE(ui.deliver_messages());
    const auto reply_2 = ui.try_call(current, "read");
    ASSERT_TRUE(reply_2.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_2.value_if()).at(0)), 9);
}
} // namespace atlas::scripting::tests
