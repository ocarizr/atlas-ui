/** @file @brief Shared interpreter instances and independent application-domain lifetimes. */
#include <array>
#include <atlas/scripting/domain.hpp>
#include <gtest/gtest.h>

namespace atlas::scripting::tests
{
/// @brief Instance locals and globals stay isolated while both use the same physical interpreter.
TEST(script_domain, InstancesShareInterpreterWithoutSharingBehaviorState)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("hud", model));
    ASSERT_TRUE(ui.register_source(
        {"counter", 1, "@counter.lua",
         "local count=0; return {tick=function() count=count+1; return count end}"}));
    auto first = ui.create({"counter", "hud"});
    ASSERT_NE(first.sequence, 0U);
    auto second = ui.create({"counter", "hud"});
    ASSERT_NE(second.sequence, 0U);
    model->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    const auto reply_1 = ui.try_call(first, "tick");
    ASSERT_TRUE(reply_1.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_1.value_if()).at(0)), 1);
    const auto reply_2 = ui.try_call(first, "tick");
    ASSERT_TRUE(reply_2.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_2.value_if()).at(0)), 2);
    const auto reply_3 = ui.try_call(second, "tick");
    ASSERT_TRUE(reply_3.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_3.value_if()).at(0)), 1);
    EXPECT_EQ(ui.inspect().interpreters, 1);
    EXPECT_EQ(ui.inspect().instances, 2);
}

/// @brief A failed instance stops the checked broadcast after its successful prefix.
TEST(script_domain, FailedBroadcastSkipsLaterInstancesAndReleasesOwner)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("hud", model));
    ASSERT_TRUE(ui.register_source({"counter", 1, "@counter.lua",
                                    "local count=0; return {tick=function() count=count+1 end,"
                                    "read=function()return count end}"}));
    ASSERT_TRUE(ui.register_source(
        {"broken", 1, "@broken.lua", "return {tick=function() error('oops') end}"}));
    const auto first = ui.create({"counter", "hud"});
    ASSERT_NE(first.sequence, 0U);
    const auto broken = ui.create({"broken", "hud"});
    ASSERT_NE(broken.sequence, 0U);
    const auto last = ui.create({"counter", "hud"});
    ASSERT_NE(last.sequence, 0U);
    model->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    const auto rejected = ui.try_dispatch("tick");
    ASSERT_NE(rejected.error_if(), nullptr);
    EXPECT_EQ(rejected.error_if()->code, script_error::lua);
    const auto broken_stats = ui.inspect(broken);
    if (!broken_stats)
    {
        FAIL() << "Expected broken stats";
    }

    EXPECT_TRUE(broken_stats->failed);
    const auto first_stats = ui.inspect(first);
    if (!first_stats)
    {
        FAIL() << "Expected first stats";
    }

    EXPECT_EQ(first_stats->calls, 1);
    const auto last_stats = ui.inspect(last);
    if (!last_stats)
    {
        FAIL() << "Expected last stats";
    }

    EXPECT_EQ(last_stats->calls, 0);
    ASSERT_TRUE(ui.remove(broken));
    ASSERT_TRUE(ui.try_dispatch("tick").has_value());
    const auto first_stats_after_2 = ui.inspect(first);
    if (!first_stats_after_2)
    {
        FAIL() << "Expected first stats after 2";
    }

    EXPECT_EQ(first_stats_after_2->calls, 2);
    const auto last_stats_after_2 = ui.inspect(last);
    if (!last_stats_after_2)
    {
        FAIL() << "Expected last stats after 2";
    }

    EXPECT_EQ(last_stats_after_2->calls, 1);
}

/// @brief Closing a UI instance never stops an independently owned application interpreter.
TEST(script_domain, ApplicationDomainOutlivesPresentation)
{
    auto ui_model = std::make_shared<mvvm::view_model>(mvvm::compile({"ui"}));
    auto app_model = std::make_shared<mvvm::view_model>(mvvm::compile({"application"}));
    domain ui, application;
    ASSERT_TRUE(ui.bind_context("ui", ui_model));
    ASSERT_TRUE(application.bind_context("state", app_model));
    source_asset source{"counter", 1, "@counter.lua",
                        "local count=0; return {tick=function() count=count+1; return count end}"};
    ASSERT_TRUE(ui.register_source(source));
    ASSERT_TRUE(application.register_source(source));
    auto menu = ui.create({"counter", "ui"});
    ASSERT_NE(menu.sequence, 0U);
    auto simulation = application.create({"counter", "state"});
    ASSERT_NE(simulation.sequence, 0U);
    ui_model->begin_frame(1);
    app_model->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    ASSERT_TRUE(application.begin_frame(1));
    ASSERT_TRUE(ui.remove(menu));
    {
        const auto failure = ui.try_call(menu, "tick");
        ASSERT_NE(failure.error_if(), nullptr);
        EXPECT_EQ(failure.error_if()->code, script_error::host);
    }
    const auto reply_4 = application.try_call(simulation, "tick");
    ASSERT_TRUE(reply_4.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_4.value_if()).at(0)), 1);
    auto reopened = ui.create({"counter", "ui"});
    ASSERT_NE(reopened.sequence, 0U);
    const auto reply_5 = ui.try_call(reopened, "tick");
    ASSERT_TRUE(reply_5.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_5.value_if()).at(0)), 1);
    EXPECT_NE(reopened.sequence, menu.sequence);
    {
        const auto failure = application.try_call(reopened, "tick");
        ASSERT_NE(failure.error_if(), nullptr);
        EXPECT_EQ(failure.error_if()->code, script_error::host);
    }
}

/// @brief Authored routes deliver typed arguments once and follow instance enable/reload lifetime.
TEST(script_domain, AuthoredEventRoutesRetireAndRebuildWithTheBehavior)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile(
        {"hud",
         {},
         {},
         {{"changed",
           {{"shown", mvvm::value_type::boolean}, {"label", mvvm::value_type::text}}}}}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("hud", model));
    ASSERT_TRUE(ui.register_source({"widget", 1, "@widget.lua", R"lua(
        local count, label = 0, ''
        return {
            changed = function(shown, text) if shown then count, label = count + 1, text end end,
            read = function() return count, label end
        }
    )lua"}));
    auto active = ui.create({"widget", "hud", {{"hud", "changed", "changed"}}});
    ASSERT_NE(active.sequence, 0U);
    const auto sibling = ui.create({"widget", "hud"});
    ASSERT_NE(sibling.sequence, 0U);
    model->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    const auto event = model->description().event("changed");
    const std::array<mvvm::value, 2> args{true, std::string{"ready"}};
    model->emit(event, args);
    model->flush();
    const auto reply_6 = ui.try_call(active, "read");
    ASSERT_TRUE(reply_6.has_value());
    EXPECT_EQ((*reply_6.value_if()),
              (std::vector<mvvm::value>{std::int64_t{1}, std::string{"ready"}}));
    const auto reply_7 = ui.try_call(sibling, "read");
    ASSERT_TRUE(reply_7.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_7.value_if()).front()), 0);
    ASSERT_TRUE(ui.set_enabled(active, false));
    model->emit(event, args);
    model->flush();
    ASSERT_TRUE(ui.set_enabled(active, true));
    const auto reply_8 = ui.try_call(active, "read");
    ASSERT_TRUE(reply_8.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_8.value_if()).front()), 1);
    const auto old = active;
    active = ui.reload(active);
    ASSERT_NE(active.sequence, 0U);
    {
        const auto failure = ui.try_call(old, "read");
        ASSERT_NE(failure.error_if(), nullptr);
        EXPECT_EQ(failure.error_if()->code, script_error::host);
    }
    model->emit(event, args);
    model->flush();
    const auto reply_9 = ui.try_call(active, "read");
    ASSERT_TRUE(reply_9.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_9.value_if()).front()), 1);
    ASSERT_TRUE(ui.register_source({"widget", 2, "@widget.lua", "return {}"}));
    {
        const auto failure = ui.try_reload(active);
        ASSERT_NE(failure.error_if(), nullptr);
        EXPECT_EQ(failure.error_if()->code, script_error::host);
    }
    model->emit(event, args);
    model->flush();
    const auto reply_10 = ui.try_call(active, "read");
    ASSERT_TRUE(reply_10.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_10.value_if()).front()), 2);
    ASSERT_TRUE(ui.remove(active));
    EXPECT_TRUE(model->flush());
}
} // namespace atlas::scripting::tests
