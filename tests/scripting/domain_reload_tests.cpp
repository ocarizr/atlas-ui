/** @file @brief Failed frame admission must not publish a replacement behavior generation. */
#include <atlas/scripting/domain.hpp>
#include <gtest/gtest.h>

namespace atlas::scripting::tests
{
/// @brief A failed allocation in a new logical context must not poison existing instances.
TEST(script_domain_reload, SharedLuaBudgetPreservesExistingInstanceAfterFailedCreate)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    session_limits limits;
    limits.max_memory_bytes = 65536;
    domain ui{limits};
    ASSERT_TRUE(ui.bind_context("hud", model));
    ASSERT_TRUE(
        ui.register_source({"main", 1, "@main.lua", "return {tick=function()return 7 end}"}));
    auto first = ui.create({"main", "hud"});
    ASSERT_NE(first.sequence, 0U);
    bool exhausted = false;
    for (std::size_t i = 0; i < 128; ++i)
    {
        const auto instance = ui.try_create({"main", "hud"});
        if (!instance.has_value())
        {
            exhausted = true;
            break;
        }
    }

    ASSERT_TRUE(exhausted);
    EXPECT_LE(ui.inspect().lua_bytes, limits.max_memory_bytes);
    model->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    const auto reply_1 = ui.try_call(first, "tick");
    ASSERT_TRUE(reply_1.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_1.value_if()).at(0)), 7);
}

/// @brief Invalid execution policies fail before a domain can retain catalog sources.
TEST(script_domain_reload, RejectsInvalidDomainLimits)
{
    session_limits limits;
    limits.max_memory_bytes = 1;
    EXPECT_FALSE(domain{limits}.valid());
}

/// @brief Reload remains transactional through frame admission, including native coordinator
/// errors.
TEST(script_domain_reload, FrameAdmissionFailurePreservesOldLuaLocals)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("hud", model));
    ASSERT_TRUE(ui.register_source(
        {"main", 1, "@main.lua",
         "local value=0;return {tick=function()value=value+1;return value end}"}));
    auto instance = ui.create({"main", "hud"});
    ASSERT_NE(instance.sequence, 0U);
    model->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    const auto reply_2 = ui.try_call(instance, "tick");
    ASSERT_TRUE(reply_2.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_2.value_if()).at(0)), 1);
    model->begin_frame(2);
    {
        const auto failure = ui.try_reload(instance);
        ASSERT_NE(failure.error_if(), nullptr);
        EXPECT_EQ(failure.error_if()->code, script_error::host);
    }
    ASSERT_TRUE(ui.begin_frame(2));
    const auto reply_3 = ui.try_call(instance, "tick");
    ASSERT_TRUE(reply_3.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_3.value_if()).at(0)), 2);
}

/// @brief Disabled presentation can reload independently of its inactive model's frame.
TEST(script_domain_reload, DisabledReloadWaitsForActivationFrame)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("hud", model));
    ASSERT_TRUE(ui.register_source({"main", 1, "@main.lua", "return {tick=function()end}"}));
    auto instance = ui.create({"main", "hud"});
    ASSERT_NE(instance.sequence, 0U);
    model->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    ASSERT_TRUE(ui.set_enabled(instance, false));
    ASSERT_TRUE(ui.begin_frame(2));
    instance = ui.reload(instance);
    ASSERT_NE(instance.sequence, 0U);
    EXPECT_FALSE(ui.set_enabled(instance, true));
    model->begin_frame(2);
    ASSERT_TRUE(ui.set_enabled(instance, true));
    EXPECT_TRUE(ui.try_call(instance, "tick").has_value());
}
} // namespace atlas::scripting::tests
