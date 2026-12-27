/** @file @brief Shared domains retain isolation and transactional recovery under failures. */
#include <array>
#include <atlas/scripting/domain.hpp>
#include <gtest/gtest.h>
#include <thread>

namespace atlas::scripting::tests
{
/// @brief Mutable globals and public library tables never affect another instance's environment.
TEST(script_domain_failures, GlobalsAndLibrariesAreIsolated)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("hud", model));
    ASSERT_TRUE(ui.register_source({"main", 1, "@main.lua", R"(
        assert(marker==nil)
        return {poison=function() marker=1;math.abs=nil;string.sub=nil end,
                probe=function() assert(marker==nil and math.abs(-1)==1 and ('text'):sub(1,1)=='t') end}
    )"}));
    auto first = ui.create({"main", "hud"});
    ASSERT_NE(first.sequence, 0U);
    auto second = ui.create({"main", "hud"});
    ASSERT_NE(second.sequence, 0U);
    model->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    ASSERT_TRUE(ui.try_call(first, "poison").has_value());
    EXPECT_TRUE(ui.try_call(second, "probe").has_value());
}

/// @brief A failed reload preserves both the original behavior generation and its native mailbox.
TEST(script_domain_failures, FailedReloadPreservesWorkAndSuccessfulReloadCancelsIt)
{
    auto model =
        std::make_shared<mvvm::view_model>(mvvm::compile({"state", {{"count", std::int64_t{0}}}}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("hud", model));
    const std::string text = "local count=model.field('count');return "
                             "{tick=function()model.request('load')end,on_result=function(id,ok,v)"
                             "model.set(count,v)end}";
    ASSERT_TRUE(ui.register_source({"main", 1, "@main.lua", text}));
    auto instance = ui.create({"main", "hud"});
    ASSERT_NE(instance.sequence, 0U);
    model->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    ASSERT_TRUE(ui.try_call(instance, "tick").has_value());
    auto work = ui.take_requests();
    ASSERT_EQ(work.size(), 1);
    ASSERT_TRUE(ui.register_source({"main", 2, "@main.lua", "invalid Lua"}));
    {
        const auto failure = ui.try_reload(instance);
        ASSERT_NE(failure.error_if(), nullptr);
        EXPECT_EQ(failure.error_if()->code, script_error::lua);
    }
    const std::array<mvvm::value, 1> values{std::int64_t{7}};
    EXPECT_TRUE(work[0].work.complete(values));
    ASSERT_TRUE(ui.deliver_results());
    model->flush();
    EXPECT_EQ(model->integer(model->description().field("count")), 7);
    ASSERT_TRUE(ui.try_call(instance, "tick").has_value());
    work = ui.take_requests();
    ASSERT_EQ(work.size(), 1);
    ASSERT_TRUE(ui.register_source({"main", 3, "@main.lua", text}));
    auto replacement = ui.reload(instance);
    ASSERT_NE(replacement.sequence, 0U);
    EXPECT_TRUE(work[0].work.cancellation.stop_requested());
    EXPECT_FALSE(work[0].work.complete(values));
    {
        const auto failure = ui.try_call(instance, "tick");
        ASSERT_NE(failure.error_if(), nullptr);
        EXPECT_EQ(failure.error_if()->code, script_error::host);
    }
    EXPECT_TRUE(ui.try_call(replacement, "tick").has_value());
}

/// @brief Failed producers cannot publish their staged model writes or listener registrations.
TEST(script_domain_failures, ListenerAndModelDemandsRollBackTogether)
{
    auto model =
        std::make_shared<mvvm::view_model>(mvvm::compile({"state", {{"count", std::int64_t{0}}}}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("hud", model));
    ASSERT_TRUE(ui.register_source({"main", 1, "@main.lua", R"(
        local count=model.field('count')
        return {tick=function()model.subscribe(count,'changed');model.set(count,99);error('failed producer')end,
                changed=function()error('must never run')end}
    )"}));
    auto instance = ui.create({"main", "hud"});
    ASSERT_NE(instance.sequence, 0U);
    model->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    {
        const auto failure = ui.try_call(instance, "tick");
        ASSERT_NE(failure.error_if(), nullptr);
        EXPECT_EQ(failure.error_if()->code, script_error::lua);
    }
    EXPECT_EQ(model->inspect().commands, 0);
    ASSERT_TRUE(ui.set_enabled(instance, false));
    ASSERT_TRUE(ui.synchronize());
    model->set(model->description().field("count"), std::int64_t{1});
    EXPECT_TRUE(model->flush());
}

/// @brief Separate domain lifetimes do not relax the coordinator's fixed thread affinity.
TEST(script_domain_failures, ForeignThreadCannotEnterDomain)
{
    domain ui;
    std::jthread other{[&]
                       {
                           EXPECT_FALSE(ui.valid());
                           EXPECT_EQ(ui.inspect().instances, 0U);
                           {
                               const auto failure = ui.try_begin_frame(1);
                               ASSERT_NE(failure.error_if(), nullptr);
                               EXPECT_EQ(failure.error_if()->code, script_error::host);
                           }
                       }};
    other.join();
    EXPECT_EQ(ui.inspect().instances, 0);
}

/// @brief Imports have no filesystem fallback and cyclic modules cannot recurse until stack
/// exhaustion.
class invalid_domain_module : public ::testing::TestWithParam<const char*>
{
};

/// @brief Each invalid dependency fails safely without admitting an unregistered module.
TEST_P(invalid_domain_module, RejectsMissingCyclicOrValuelessModule)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("hud", model));
    ASSERT_TRUE(ui.register_source({"bad", 1, "@bad.lua", GetParam()}));
    ASSERT_TRUE(ui.register_source(
        {"main", 1, "@main.lua", "return {tick=function() require('bad') end}"}));
    auto instance = ui.create({"main", "hud"});
    ASSERT_NE(instance.sequence, 0U);
    model->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    {
        const auto failure = ui.try_call(instance, "tick");
        ASSERT_NE(failure.error_if(), nullptr);
        EXPECT_EQ(failure.error_if()->code, script_error::host);
    }
    const auto instance_stats = ui.inspect(instance);
    if (!instance_stats)
    {
        FAIL() << "Expected instance stats";
    }

    EXPECT_TRUE(instance_stats->failed);
}

INSTANTIATE_TEST_SUITE_P(catalog, invalid_domain_module,
                         ::testing::Values("return require('bad')",
                                           "return require('unregistered')", "return nil"));
} // namespace atlas::scripting::tests
