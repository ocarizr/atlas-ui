/** @file @brief The default library exposes no active debugger capability or transport calls. */
#include <atlas/scripting/session.hpp>
#include <gtest/gtest.h>

namespace atlas::scripting::tests
{
/// @brief Development attachment cannot be enabled by a caller of a normal compiled library.
TEST(script_capabilities, DefaultLibraryRejectsDebugger)
{
    EXPECT_FALSE(session::debugger_available());
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    session behavior{model};
    ASSERT_TRUE(behavior.load("return {tick=function() assert(debug==nil) end}"));
    EXPECT_FALSE(behavior.attach_debugger({"return {}", {}}).has_value());
    EXPECT_FALSE(behavior.inspect().failed);
    model->begin_frame(1);
    ASSERT_TRUE(behavior.begin_frame(1));
    EXPECT_TRUE(behavior.try_call("tick").has_value());
}
} // namespace atlas::scripting::tests
