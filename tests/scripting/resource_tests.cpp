/** @file @brief Lua PMR failures and teardown preserve retained-resource ownership. */
#include "counting_resource.hpp"
#include <atlas/scripting/session.hpp>
#include <gtest/gtest.h>

namespace atlas::scripting::tests
{
/// @brief Protected stack unwinding releases all Lua PMR blocks after errors and reloads.
TEST(script_memory, ReclaimsEveryLuaAllocationAcrossFaultsAndReloads)
{
    auto resource = std::make_shared<mvvm::benchmarks::counting_resource>();
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    {
        session_limits limits;
        limits.admit_storage = [resource](std::size_t bytes)
        {
            return resource->admit(bytes);
        };
        session script{model, limits, resource};
        ASSERT_TRUE(script.load(
            "return {tick=function() local text=string.rep('x',4096); error(text) end}"));
        model->begin_frame(1);
        ASSERT_TRUE(script.begin_frame(1));
        {
            const auto failure = script.try_call("tick");
            ASSERT_NE(failure.error_if(), nullptr);
            EXPECT_EQ(failure.error_if()->code, script_error::lua);
        }
        EXPECT_GT(resource->live_bytes, 0);
        for (int generation = 0; generation < 5; ++generation)
        {
            ASSERT_TRUE(script.load("return {}"));
            EXPECT_GT(script.inspect().lua_bytes, 0);
            EXPECT_LE(script.inspect().lua_bytes, script.inspect().lua_peak_bytes);
        }
    }
    EXPECT_EQ(resource->live_bytes, 0);
}

/// @brief Candidate VM allocation failure does not retire the current healthy interpreter.
TEST(script_memory, AllocationFailurePreservesOldGenerationAndResourceCleanup)
{
    auto resource = std::make_shared<mvvm::benchmarks::counting_resource>();
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    {
        session_limits limits;
        limits.admit_storage = [resource](std::size_t bytes)
        {
            return resource->admit(bytes);
        };
        session script{model, limits, resource};
        ASSERT_TRUE(script.load("return {tick=function() return true end}"));
        resource->reject = true;
        {
            const auto failure = script.try_load("return {}");
            ASSERT_NE(failure.error_if(), nullptr);
            EXPECT_EQ(failure.error_if()->code, script_error::memory);
        }
        resource->reject = false;
        model->begin_frame(1);
        ASSERT_TRUE(script.begin_frame(1));
        const auto reply_1 = script.try_call("tick");
        ASSERT_TRUE(reply_1.has_value());
        EXPECT_TRUE(std::get<bool>((*reply_1.value_if()).at(0)));
    }
    EXPECT_EQ(resource->live_bytes, 0);
}
} // namespace atlas::scripting::tests
