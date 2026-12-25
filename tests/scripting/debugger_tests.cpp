/** @file @brief Embedded Lua debugger protocol and quota contracts. */
#include "debugger_fixture.hpp"

namespace atlas::scripting::tests
{
/// @brief Protected source errors retain the supplied debugger-facing source identity.
TEST(lua_development, PreservesSourceIdentityInErrors)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    session behavior{model};
    ASSERT_TRUE(behavior.load("return {tick=function() error('named failure') end}",
                              "@/project/scripts/ui/menu.lua"));
    model->begin_frame(1);
    ASSERT_TRUE(behavior.begin_frame(1));
    const auto failed = behavior.try_call("tick");
    ASSERT_NE(failed.error_if(), nullptr);
    EXPECT_EQ(failed.error_if()->code, script_error::lua);
    EXPECT_NE(failed.error_if()->message().find("project/scripts/ui/menu.lua"),
              std::string_view::npos);
}

/// @brief LuaPanda's pure Lua backend attaches under Lua 5.5.1 C++ while application globals stay
/// restricted.
TEST(lua_development, RealAgentAttachesAndDetachesWithoutLeakingCapabilities)
{
    ASSERT_TRUE(session::debugger_available());
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    session behavior{model};
    ASSERT_TRUE(
        behavior.load("return {tick=function() assert(debug==nil and io==nil and package==nil and "
                      "pcall==nil) end}",
                      "@/project/scripts/ui/menu.lua"));
    auto peer = std::make_shared<debug_peer>();
    peer->messages = {
        R"({"cmd":"initSuccess","callbackId":"1","info":{"luaFileExtension":"lua","TempFilePath":"project","cwd":"/project","useCHook":"false","stopOnEntry":"false","autoPathMode":"false","logLevel":"2","adapterVersion":"3.3.0"}}|*|)",
        R"({"cmd":"continue","callbackId":"2","info":{}}|*|)"};
    ASSERT_TRUE(behavior.attach_debugger({agent_source(), peer, 8818}).has_value());
    model->begin_frame(1);
    ASSERT_TRUE(behavior.begin_frame(1));
    EXPECT_TRUE(behavior.try_call("tick").has_value());
    EXPECT_FALSE(peer->sent.empty());
    ASSERT_TRUE(behavior.detach_debugger().has_value());
    EXPECT_TRUE(peer->closed);
}

/// @brief Debugger hooks cannot remove the application instruction quota.
TEST(lua_development, DebugHookCannotDisableQuota)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    session_limits limits;
    limits.max_instructions = 1000;
    session behavior{model, limits};
    ASSERT_TRUE(behavior.load("return {tick=function() while true do end end}"));
    const auto agent = "debug.sethook(function() end,'l');return {start=function() end}";
    auto peer = std::make_shared<debug_peer>();
    ASSERT_TRUE(behavior.attach_debugger({agent, peer, 8818}).has_value());
    model->begin_frame(1);
    ASSERT_TRUE(behavior.begin_frame(1));
    EXPECT_FALSE(behavior.try_call("tick").has_value());
}

/// @brief Breakpoints expose the mapped call stack and local values in the embedded C++ runtime.
TEST(lua_development, RealAgentBreaksAndInspectsLocals)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    session behavior{model};
    ASSERT_TRUE(behavior.load(
        "return {tick=function()\n local answer=41\n answer=answer+1\n return answer\nend}",
        "@/project/scripts/ui/menu.lua"));
    auto peer = std::make_shared<debug_peer>();
    peer->gate = 2;
    peer->messages = {
        R"({"cmd":"initSuccess","callbackId":"1","info":{"luaFileExtension":"lua","TempFilePath":"project","cwd":"/project","useCHook":"false","stopOnEntry":"false","autoPathMode":"false","logLevel":"2","adapterVersion":"3.3.0"}}|*|)",
        R"({"cmd":"setBreakPoint","callbackId":"2","info":{"path":"/project/scripts/ui/menu.lua","bks":[{"line":3,"type":2}]}}|*|)",
        R"({"cmd":"getVariable","callbackId":"3","info":{"varRef":"10000","stackId":"2"}}|*|)",
        R"({"cmd":"getWatchedVariable","callbackId":"4","info":{"varName":"answer","stackId":"2"}}|*|)",
        R"({"cmd":"stopOnStep","callbackId":"5","info":{}}|*|)",
        R"({"cmd":"continue","callbackId":"6","info":{}}|*|)"};
    ASSERT_TRUE(behavior.attach_debugger({agent_source(), peer, 8818}).has_value());
    model->begin_frame(1);
    ASSERT_TRUE(behavior.begin_frame(1));
    EXPECT_TRUE(behavior.try_call("tick").has_value());
    std::string output;
    for (const auto& message : peer->sent)
    {
        output += message;
    }

    EXPECT_NE(output.find("stopOnBreakpoint"), std::string::npos) << output;
    EXPECT_NE(output.find("menu.lua"), std::string::npos) << output;
    EXPECT_NE(output.find("answer"), std::string::npos) << output;
    EXPECT_NE(output.find("41"), std::string::npos) << output;
    EXPECT_NE(output.find("stopOnStep"), std::string::npos) << output;
}
} // namespace atlas::scripting::tests
