/** @file @brief Script-created listeners apply at safe boundaries and retire with instance scopes.
 */
#include <atlas/scripting/domain.hpp>
#include <gtest/gtest.h>

/// @brief An authoring check must never call the compiled Lua chunk.
TEST(lua_handler_contract, CompilesDeclaredHandlersWithoutExecutingTheChunk)
{
    const auto handlers = atlas::scripting::declared_event_handlers(R"lua(
-- Widget callbacks
---@atlas-handler on_ready
error("do not execute while authoring")
return {on_ready = function() end}
)lua");
    if (!handlers)
    {
        FAIL() << "Expected handlers";
    }

    EXPECT_EQ(*handlers, (std::vector<std::string>{"on_ready"}));
    EXPECT_FALSE(atlas::scripting::declared_event_handlers("---@atlas-handler on_ready\nreturn {"));
    EXPECT_FALSE(atlas::scripting::declared_event_handlers(
        "---@atlas-handler on_ready\n---@atlas-handler on_ready\nreturn {}"));
    const auto ignored =
        atlas::scripting::declared_event_handlers("--[=[\n---@atlas-handler fake\n]=]\nreturn {}");
    if (!ignored)
    {
        FAIL() << "Expected ignored";
    }

    EXPECT_TRUE(ignored->empty());
}

namespace atlas::scripting::tests
{
/// @brief Registration and removal from Lua never mutate a model's active listener traversal.
TEST(script_domain_observers, ChangesApplyOnlyAtExplicitSynchronization)
{
    auto model = std::make_shared<mvvm::view_model>(
        mvvm::compile({"state", {{"count", std::int64_t{0}}, {"mirror", std::int64_t{0}}}}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("hud", model));
    ASSERT_TRUE(ui.register_source({"listener", 1, "@listener.lua", R"(
        local count=model.field('count')
        local mirror=model.field('mirror')
        local token
        return {
            enable=function() token=model.subscribe(count,'changed') end,
            changed=function(value) model.set(mirror,value);model.unsubscribe(token) end
        }
    )"}));
    auto instance = ui.create({"listener", "hud"});
    ASSERT_NE(instance.sequence, 0U);
    model->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    ASSERT_TRUE(ui.try_call(instance, "enable").has_value());
    model->set(model->description().field("count"), std::int64_t{1});
    model->flush();
    EXPECT_EQ(model->integer(model->description().field("mirror")), 0);
    ASSERT_TRUE(ui.synchronize());
    model->set(model->description().field("count"), std::int64_t{2});
    model->flush();
    EXPECT_EQ(model->integer(model->description().field("mirror")), 2);
    ASSERT_TRUE(ui.synchronize());
    model->set(model->description().field("count"), std::int64_t{3});
    model->flush();
    EXPECT_EQ(model->integer(model->description().field("mirror")), 2);
}

/// @brief Disabling presentation removes scoped listeners and cancels old native requests.
TEST(script_domain_observers, DisableCancelsListenersAndOutstandingWork)
{
    auto model =
        std::make_shared<mvvm::view_model>(mvvm::compile({"state", {{"count", std::int64_t{0}}}}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("hud", model));
    ASSERT_TRUE(ui.register_source({"listener", 1, "@listener.lua", R"(
        local count=model.field('count')
        return {enable=function() model.subscribe(count,'changed');model.request('load') end,
                changed=function() error('disabled listener must not run') end}
    )"}));
    auto instance = ui.create({"listener", "hud"});
    ASSERT_NE(instance.sequence, 0U);
    model->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    ASSERT_TRUE(ui.try_call(instance, "enable").has_value());
    ASSERT_TRUE(ui.synchronize());
    auto requests = ui.take_requests();
    ASSERT_EQ(requests.size(), 1);
    ASSERT_TRUE(ui.set_enabled(instance, false));
    EXPECT_TRUE(requests[0].work.cancellation.stop_requested());
    EXPECT_FALSE(requests[0].work.complete());
    model->set(model->description().field("count"), std::int64_t{1});
    EXPECT_TRUE(model->flush());
    {
        const auto failure = ui.try_call(instance, "enable");
        ASSERT_NE(failure.error_if(), nullptr);
        EXPECT_EQ(failure.error_if()->code, script_error::host);
    }
}

/// @brief A script-created listener cannot duplicate or retire its own authored route.
TEST(script_domain_observers, AuthoredEventRouteDeduplicatesScriptSubscription)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"hud", {}, {}, {{"changed"}}}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("hud", model));
    ASSERT_TRUE(ui.register_source({"widget", 1, "@widget.lua", R"lua(
        local count, token = 0, nil
        return {
            subscribe = function() token = model.subscribe(model.event('changed'), 'changed') end,
            unsubscribe = function() model.unsubscribe(token) end,
            changed = function() count = count + 1 end,
            read = function() return count end
        }
    )lua"}));
    {
        const auto failure = ui.try_create({"widget", "hud", {{"hud", "changed", "missing"}}});
        ASSERT_NE(failure.error_if(), nullptr);
        EXPECT_EQ(failure.error_if()->code, script_error::host);
    }
    EXPECT_EQ(ui.inspect().instances, 0U);
    const auto widget = ui.create({"widget", "hud", {{"hud", "changed", "changed"}}});
    ASSERT_NE(widget.sequence, 0U);
    model->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    ASSERT_TRUE(ui.try_call(widget, "subscribe").has_value());
    ASSERT_TRUE(ui.synchronize());
    const auto changed = model->description().event("changed");
    model->emit(changed);
    model->flush();
    const auto reply_4 = ui.try_call(widget, "read");
    ASSERT_TRUE(reply_4.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_4.value_if()).front()), 1);
    ASSERT_TRUE(ui.try_call(widget, "unsubscribe").has_value());
    ASSERT_TRUE(ui.synchronize());
    model->emit(changed);
    model->flush();
    const auto reply_6 = ui.try_call(widget, "read");
    ASSERT_TRUE(reply_6.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_6.value_if()).front()), 2);
}
} // namespace atlas::scripting::tests
