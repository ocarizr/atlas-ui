/** @file @brief Catalog bytes provide isolated modules and immutable per-instance source snapshots.
 */
#include <atlas/scripting/domain.hpp>
#include <gtest/gtest.h>

namespace atlas::scripting::tests
{
/// @brief Catalog publication cannot silently change an existing instance's unloaded dependencies.
TEST(script_domain_catalog, ModuleRevisionsRemainPinnedUntilReload)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("hud", model));
    ASSERT_TRUE(ui.register_source({"helper", 1, "@helper.lua", "return {value=1}"}));
    ASSERT_TRUE(ui.register_source(
        {"main", 1, "@main.lua", "return {tick=function() return require('helper').value end}"}));
    auto first = ui.create({"main", "hud"});
    ASSERT_NE(first.sequence, 0U);
    ASSERT_TRUE(ui.register_source({"helper", 2, "@helper.lua", "return {value=2}"}));
    auto second = ui.create({"main", "hud"});
    ASSERT_NE(second.sequence, 0U);
    model->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    const auto reply_1 = ui.try_call(first, "tick");
    ASSERT_TRUE(reply_1.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_1.value_if()).at(0)), 1);
    const auto reply_2 = ui.try_call(second, "tick");
    ASSERT_TRUE(reply_2.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_2.value_if()).at(0)), 2);
    auto updated = ui.reload(first);
    ASSERT_NE(updated.sequence, 0U);
    {
        const auto failure = ui.try_call(first, "tick");
        ASSERT_NE(failure.error_if(), nullptr);
        EXPECT_EQ(failure.error_if()->code, script_error::host);
    }
    const auto reply_3 = ui.try_call(updated, "tick");
    ASSERT_TRUE(reply_3.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_3.value_if()).at(0)), 2);
}

/// @brief A module cache belongs to its behavior instance, even inside one physical VM.
TEST(script_domain_catalog, ModulesCannotShareMutableStateBetweenInstances)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("hud", model));
    ASSERT_TRUE(ui.register_source({"helper", 1, "@helper.lua", "return {value=0}"}));
    ASSERT_TRUE(ui.register_source({"main", 1, "@main.lua",
                                    "local h=require('helper');return {tick=function() "
                                    "h.value=h.value+1;return h.value end}"}));
    auto first = ui.create({"main", "hud"});
    ASSERT_NE(first.sequence, 0U);
    auto second = ui.create({"main", "hud"});
    ASSERT_NE(second.sequence, 0U);
    model->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    const auto reply_4 = ui.try_call(first, "tick");
    ASSERT_TRUE(reply_4.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_4.value_if()).at(0)), 1);
    const auto reply_5 = ui.try_call(first, "tick");
    ASSERT_TRUE(reply_5.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_5.value_if()).at(0)), 2);
    const auto reply_6 = ui.try_call(second, "tick");
    ASSERT_TRUE(reply_6.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_6.value_if()).at(0)), 1);
}
} // namespace atlas::scripting::tests
