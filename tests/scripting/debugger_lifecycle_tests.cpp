/** @file @brief Development attachment rollback, generation retirement and owner isolation. */
#include "debugger_fixture.hpp"
#include <thread>

namespace atlas::scripting::tests
{
/// @brief Missing editor listeners fail attachment explicitly instead of reporting success.
TEST(lua_debugger_lifecycle, UnavailableAdapterRestoresHealthySession)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    session behavior{model};
    ASSERT_TRUE(behavior.load("return {tick=function() end}"));
    auto peer = std::make_shared<debug_peer>();
    peer->available = false;
    EXPECT_FALSE(behavior.attach_debugger({agent_source(), peer}).has_value());
    EXPECT_TRUE(peer->closed);
    EXPECT_FALSE(behavior.inspect().failed);
}

/// @brief Invalid agent initialization must restore the restricted healthy application VM.
TEST(lua_debugger_lifecycle, FailedAttachRestoresApplication)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    session behavior{model};
    ASSERT_TRUE(
        behavior.load("return {tick=function() assert(debug==nil and os==nil and io==nil) end}"));
    auto peer = std::make_shared<debug_peer>();
    EXPECT_FALSE(behavior.attach_debugger({"error('bad debugger')", peer}).has_value());
    EXPECT_TRUE(peer->closed);
    EXPECT_FALSE(behavior.inspect().failed);
    model->begin_frame(1);
    ASSERT_TRUE(behavior.begin_frame(1));
    EXPECT_TRUE(behavior.try_call("tick").has_value());
}

/// @brief Module authorization compares the entire Lua string, including embedded zeros.
TEST(lua_debugger_lifecycle, RequiresExactPrivateModuleNames)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    session behavior{model};
    ASSERT_TRUE(behavior.load("return {tick=function() end}"));
    auto peer = std::make_shared<debug_peer>();
    const auto attached = behavior.attach_debugger({R"(
        assert(require("math") == math)
        assert(not pcall(require, "math\0extra"))
        assert(not pcall(require, "socket.core\0extra"))
        return {start=function() end}
    )",
                                                    peer});
    EXPECT_TRUE(attached.has_value());
}

/// @brief A rejected socket write cannot masquerade as a successful agent startup.
TEST(lua_debugger_lifecycle, RejectedWriteRollsBackTransport)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    session behavior{model};
    ASSERT_TRUE(behavior.try_load("return {}").has_value());
    auto peer = std::make_shared<debug_peer>();
    peer->accepting_writes = false;
    const auto failed = behavior.attach_debugger({R"(
        return {start=function()
            local sock = require("socket.core").tcp()
            sock:send("hello")
        end}
    )",
                                                  peer});
    ASSERT_NE(failed.error_if(), nullptr);
    EXPECT_EQ(failed.error_if()->code, script_error::host);
    EXPECT_TRUE(peer->closed);
    EXPECT_TRUE(peer->sent.empty());
    EXPECT_FALSE(behavior.inspect().failed);
    ASSERT_TRUE(behavior.attach_debugger({"return {start=function() end}", peer}).has_value());
}

/// @brief Successful reload closes the old attachment; failed replacement preserves it.
TEST(lua_debugger_lifecycle, ReloadRetiresOnlySuccessfulGeneration)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    session behavior{model};
    ASSERT_TRUE(behavior.load("return {tick=function() end}"));
    auto peer = std::make_shared<debug_peer>();
    ASSERT_TRUE(behavior.attach_debugger({"return {start=function() end}", peer}).has_value());
    EXPECT_FALSE(behavior.try_load("invalid Lua").has_value());
    EXPECT_FALSE(peer->closed);
    EXPECT_FALSE(behavior.attach_debugger({"return {}", peer}).has_value());
    ASSERT_TRUE(behavior.load("return {tick=function() end}"));
    EXPECT_TRUE(peer->closed);
}

/// @brief A source-mapping typo never replaces an already admitted session generation.
TEST(lua_debugger_lifecycle, RejectsInvalidSourceIdentity)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    session behavior{model};
    ASSERT_TRUE(behavior.load("return {tick=function() end}"));
    for (const auto* name : {"", "bad\nname", "bad\rname"})
    {
        EXPECT_FALSE(behavior.try_load("return {}", name).has_value());
    }

    EXPECT_FALSE(behavior.inspect().failed);
    model->begin_frame(1);
    ASSERT_TRUE(behavior.begin_frame(1));
    EXPECT_TRUE(behavior.try_call("tick").has_value());
}

/// @brief Transport callbacks are owner work, never invoked by a foreign thread.
TEST(lua_debugger_lifecycle, RejectsForeignAttachmentBeforeTransportAccess)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    session behavior{model};
    ASSERT_TRUE(behavior.load("return {}"));
    auto peer = std::make_shared<debug_peer>();
    bool rejected = false;
    std::thread other{
        [&]
        {
            rejected =
                !behavior.attach_debugger({"return {start=function() end}", peer}).has_value();
        }};
    other.join();
    EXPECT_TRUE(rejected);
    EXPECT_FALSE(peer->closed);
    EXPECT_TRUE(peer->sent.empty());
}

/// @brief Removing the optional subscription cannot remove the library's quota hook.
TEST(lua_debugger_lifecycle, RemovingAgentHookKeepsQuota)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    session_limits limits;
    limits.max_instructions = 1000;
    session behavior{model, limits};
    ASSERT_TRUE(behavior.load("return {tick=function() while true do end end}"));
    auto peer = std::make_shared<debug_peer>();
    ASSERT_TRUE(behavior.attach_debugger({"debug.sethook();return {start=function() end}", peer})
                    .has_value());
    model->begin_frame(1);
    ASSERT_TRUE(behavior.begin_frame(1));
    EXPECT_FALSE(behavior.try_call("tick").has_value());
    EXPECT_TRUE(behavior.inspect().failed);
}
} // namespace atlas::scripting::tests
