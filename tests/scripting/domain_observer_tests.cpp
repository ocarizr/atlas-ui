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
    EXPECT_EQ(handlers, (std::vector<std::string>{"on_ready"}));
    EXPECT_THROW(
        (void)atlas::scripting::declared_event_handlers("---@atlas-handler on_ready\nreturn {"),
        std::invalid_argument);
    EXPECT_THROW((void)atlas::scripting::declared_event_handlers(
                     "---@atlas-handler on_ready\n---@atlas-handler on_ready\nreturn {}"),
                 std::invalid_argument);
    EXPECT_TRUE(
        atlas::scripting::declared_event_handlers("--[=[\n---@atlas-handler fake\n]=]\nreturn {}")
            .empty());
}

namespace atlas::scripting::tests
{
/// @brief Registration and removal from Lua never mutate a model's active listener traversal.
TEST(script_domain_observers, ChangesApplyOnlyAtExplicitSynchronization)
{
    auto model = std::make_shared<mvvm::view_model>(
        mvvm::compile({"state", {{"count", std::int64_t{0}}, {"mirror", std::int64_t{0}}}}));
    domain ui;
    ui.bind_context("hud", model);
    ui.register_source({"listener", 1, "@listener.lua", R"(
        local count=model.field('count')
        local mirror=model.field('mirror')
        local token
        return {
            enable=function() token=model.subscribe(count,'changed') end,
            changed=function(value) model.set(mirror,value);model.unsubscribe(token) end
        }
    )"});
    auto instance = ui.create({"listener", "hud"});
    model->begin_frame(1);
    ui.begin_frame(1);
    ui.call(instance, "enable");
    model->set(model->description().field("count"), std::int64_t{1});
    model->flush();
    EXPECT_EQ(model->integer(model->description().field("mirror")), 0);
    ui.synchronize();
    model->set(model->description().field("count"), std::int64_t{2});
    model->flush();
    EXPECT_EQ(model->integer(model->description().field("mirror")), 2);
    ui.synchronize();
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
    ui.bind_context("hud", model);
    ui.register_source({"listener", 1, "@listener.lua", R"(
        local count=model.field('count')
        return {enable=function() model.subscribe(count,'changed');model.request('load') end,
                changed=function() error('disabled listener must not run') end}
    )"});
    auto instance = ui.create({"listener", "hud"});
    model->begin_frame(1);
    ui.begin_frame(1);
    ui.call(instance, "enable");
    ui.synchronize();
    auto requests = ui.take_requests();
    ASSERT_EQ(requests.size(), 1);
    ui.set_enabled(instance, false);
    EXPECT_TRUE(requests[0].work.cancellation.stop_requested());
    EXPECT_FALSE(requests[0].work.complete());
    model->set(model->description().field("count"), std::int64_t{1});
    EXPECT_NO_THROW(model->flush());
    EXPECT_THROW(ui.call(instance, "enable"), std::logic_error);
}

/// @brief A script-created listener cannot duplicate or retire its own authored route.
TEST(script_domain_observers, AuthoredEventRouteDeduplicatesScriptSubscription)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"hud", {}, {}, {{"changed"}}}));
    domain ui;
    ui.bind_context("hud", model);
    ui.register_source({"widget", 1, "@widget.lua", R"lua(
        local count, token = 0, nil
        return {
            subscribe = function() token = model.subscribe(model.event('changed'), 'changed') end,
            unsubscribe = function() model.unsubscribe(token) end,
            changed = function() count = count + 1 end,
            read = function() return count end
        }
    )lua"});
    EXPECT_THROW(ui.create({"widget", "hud", {{"hud", "changed", "missing"}}}),
                 std::invalid_argument);
    EXPECT_EQ(ui.inspect().instances, 0U);
    const auto widget = ui.create({"widget", "hud", {{"hud", "changed", "changed"}}});
    model->begin_frame(1);
    ui.begin_frame(1);
    ui.call(widget, "subscribe");
    ui.synchronize();
    const auto changed = model->description().event("changed");
    model->emit(changed);
    model->flush();
    EXPECT_EQ(std::get<std::int64_t>(ui.call(widget, "read").front()), 1);
    ui.call(widget, "unsubscribe");
    ui.synchronize();
    model->emit(changed);
    model->flush();
    EXPECT_EQ(std::get<std::int64_t>(ui.call(widget, "read").front()), 2);
}
} // namespace atlas::scripting::tests
