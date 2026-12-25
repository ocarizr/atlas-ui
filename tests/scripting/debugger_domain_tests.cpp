/** @file @brief Debugger attachment ownership across shared interpreter generations. */
#include "debugger_fixture.hpp"
#include <atlas/scripting/domain.hpp>
#include <sstream>

namespace atlas::scripting::tests
{
namespace
{
/// @brief A trusted debug agent can catch Lua errors with its private protected-call function.
class offline_service final : public synchronous_service
{
  public:
    service_result invoke(std::span<const mvvm::value>) override
    {
        return service_result::failure(service_error::unavailable);
    } ///< Report a precise failure without an exception.
};
} // namespace

/// @brief Even a swallowed Lua error must leave the enclosing producer unable to publish.
TEST(lua_debugger_domain, CaughtServiceErrorStillRejectsProducerAndPreservesSibling)
{
    auto model =
        std::make_shared<mvvm::view_model>(mvvm::compile({"state", {{"n", std::int64_t{0}}}}));
    domain scripts;
    scripts.bind_context("view", model);
    scripts.register_service({"offline", {}, {}, std::make_shared<offline_service>()});
    scripts.register_source({"main", 1, "@main.lua",
                             "return {tick=function() return true end,"
                             "write=function() model.set(model.field('n'), 42) end}"});
    const auto target = scripts.create({"main", "view"});
    const auto sibling = scripts.create({"main", "view"});
    auto peer = std::make_shared<debug_peer>();
    // Stage before the caught fault. The remaining handler returns normally without host calls.
    // In the pinned Lua ABI registry index 2 selects the active globals.
    scripts.attach_debugger(target, {R"(
        debug.sethook(function()
            debug.sethook()
            local app = debug.getregistry()[2]
            app.model.set(app.model.field("n"), 99)
            assert(not pcall(app.native.call, "offline"))
        end, "l")
        return {start=function() end}
    )",
                                     peer});
    model->begin_frame(1);
    scripts.begin_frame(1);
    const auto failed = scripts.try_call(target, "tick");
    ASSERT_NE(failed.error_if(), nullptr);
    EXPECT_EQ(failed.error_if()->code, script_error::service);
    EXPECT_EQ(failed.error_if()->service, service_error::unavailable);
    EXPECT_EQ(model->inspect().commands, 0);
    EXPECT_TRUE(scripts.try_call(sibling, "write").has_value());
    EXPECT_EQ(model->inspect().commands, 1);
    scripts.release_context("view");
    EXPECT_TRUE(peer->closed);
}

/// @brief Reload and stale handles cannot detach a sibling or change another domain's connection.
TEST(lua_debugger_domain, ReloadRetiresOnlyTheSelectedGeneration)
{
    constexpr auto agent = "return {start=function() end}";
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    domain ui;
    ui.bind_context("view", model);
    ui.register_source({"menu", 1, "@/project/menu.lua", "return {}"});
    const auto menu = ui.create({"menu", "view"});
    const auto sibling = ui.create({"menu", "view"});
    auto menu_peer = std::make_shared<debug_peer>();
    auto sibling_peer = std::make_shared<debug_peer>();
    ui.attach_debugger(menu, {agent, menu_peer, 8818});
    ui.attach_debugger(sibling, {agent, sibling_peer, 8819});

    domain application;
    EXPECT_THROW(application.detach_debugger(menu), std::invalid_argument);
    ui.register_source({"menu", 2, "@/project/menu.lua", "invalid Lua"});
    EXPECT_THROW(ui.reload(menu), std::runtime_error);
    EXPECT_FALSE(menu_peer->closed);
    EXPECT_FALSE(sibling_peer->closed);

    ui.register_source({"menu", 3, "@/project/menu.lua", "return {}"});
    const auto replacement = ui.reload(menu);
    EXPECT_TRUE(menu_peer->closed);
    EXPECT_FALSE(sibling_peer->closed);
    EXPECT_THROW(ui.detach_debugger(menu), std::invalid_argument);
    auto replacement_peer = std::make_shared<debug_peer>();
    ui.attach_debugger(replacement, {agent, replacement_peer, 8818});
    ui.remove(sibling);
    EXPECT_TRUE(sibling_peer->closed);
    EXPECT_FALSE(replacement_peer->closed);
    ui.shutdown();
    EXPECT_TRUE(replacement_peer->closed);
}

/// @brief A debugger-attached behavior runs authored regions without emitting CPU intervals.
TEST(lua_debugger_domain, AuthoredScopesExcludeDebuggerPauses)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    auto profile = std::make_shared<diagnostics::profiler>();
    session script{model, {}, {}, {{}, profile}, {true}};
    script.load(R"(return {tick=function()
        return diagnostic.scope('authored_region', function() return 42 end)
    end})");
    script.attach_debugger({"return {start=function() end}", std::make_shared<debug_peer>()});
    model->begin_frame(1);
    script.begin_frame(1);
    EXPECT_EQ(script.call("tick"), (std::vector<mvvm::value>{std::int64_t{42}}));
    std::ostringstream paused;
    EXPECT_TRUE(profile->write_chrome_trace(paused));
    EXPECT_EQ(paused.str().find("authored_region"), std::string::npos);
    script.detach_debugger();
    script.call("tick");
    std::ostringstream normal;
    EXPECT_TRUE(profile->write_chrome_trace(normal));
    EXPECT_EQ(normal.str().find("authored_region") != std::string::npos,
              diagnostics::instrumentation_enabled);
}
} // namespace atlas::scripting::tests
