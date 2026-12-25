/** @file @brief Typed inexpensive native services preserve host errors and block reentrant Lua. */
#include <atlas/scripting/domain.hpp>
#include <gtest/gtest.h>

namespace atlas::scripting::tests
{
/// @brief External projects provide generic capabilities without linking application logic into
/// Lua.
class increment_service final : public synchronous_service
{
  public:
    service_result invoke(std::span<const mvvm::value> arguments) override
    {
        return service_result::success(
            std::vector<mvvm::value>{std::get<std::int64_t>(arguments[0]) + 1});
    } ///< Return one typed scalar.
};

/// @brief Record scalar visits to verify deterministic native-to-director registration order.
class recording_service final : public synchronous_service
{
  public:
    std::vector<std::int64_t> visits; ///< Observed scalar context order.

    service_result invoke(std::span<const mvvm::value> arguments) override
    {
        visits.push_back(std::get<std::int64_t>(arguments[0]));
        return service_result::success();
    } ///< No simulation work.
};

/// @brief Removing/recreating a registration appends it without changing earlier live order.
TEST(script_domain_services, DirectorDispatchPreservesRegistrationOrder)
{
    auto first =
        std::make_shared<mvvm::view_model>(mvvm::compile({"first", {{"id", std::int64_t{1}}}}));
    auto second =
        std::make_shared<mvvm::view_model>(mvvm::compile({"second", {{"id", std::int64_t{2}}}}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("first", first));
    ASSERT_TRUE(ui.bind_context("second", second));
    auto recorder = std::make_shared<recording_service>();
    ASSERT_TRUE(ui.register_service({"record", {mvvm::value_type::integer}, {}, recorder}));
    ASSERT_TRUE(ui.register_source({"main", 1, "@main.lua",
                                    "local id=model.field('id');return "
                                    "{tick=function()native.call('record',model.get(id))end}"}));
    auto a = ui.create({"main", "first"});
    ASSERT_NE(a.sequence, 0U);
    ASSERT_TRUE(ui.try_create({"main", "second"}).has_value());
    first->begin_frame(1);
    second->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    ASSERT_TRUE(ui.dispatch("tick"));
    EXPECT_EQ(recorder->visits, (std::vector<std::int64_t>{1, 2}));
    recorder->visits.clear();
    ASSERT_TRUE(ui.remove(a));
    ASSERT_TRUE(ui.try_create({"main", "first"}).has_value());
    ASSERT_TRUE(ui.dispatch("tick"));
    EXPECT_EQ(recorder->visits, (std::vector<std::int64_t>{2, 1}));
}

/// @brief An external service can exercise error and reentry paths without engine-specific logic.
class failing_service final : public synchronous_service
{
  public:
    domain* runtime = nullptr; ///< Borrow only while the owning test/domain is alive.

    service_result invoke(std::span<const mvvm::value>) override
    {
        if (runtime)
        {
            const auto reentry = runtime->try_dispatch("tick");
            EXPECT_FALSE(reentry.has_value());
        }

        return service_result::failure(service_error::failed);
    } ///< Reentry must fail before reaching another Lua instance.
};

/// @brief Unexpected native faults and forbidden reentry cannot publish staged model writes.
TEST(script_domain_services, NativeErrorsAndReentryPreserveProducerRollback)
{
    auto model =
        std::make_shared<mvvm::view_model>(mvvm::compile({"state", {{"count", std::int64_t{0}}}}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("hud", model));
    auto service = std::make_shared<failing_service>();
    ASSERT_TRUE(ui.register_service({"fail", {}, {}, service}));
    ASSERT_TRUE(ui.register_source({"main", 1, "@main.lua",
                                    "local c=model.field('count');return "
                                    "{tick=function()model.set(c,99);native.call('fail')end}"}));
    auto instance = ui.create({"main", "hud"});
    ASSERT_NE(instance.sequence, 0U);
    model->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    const auto failed = ui.try_call(instance, "tick");
    ASSERT_NE(failed.error_if(), nullptr);
    EXPECT_EQ(failed.error_if()->code, script_error::service);
    EXPECT_EQ(failed.error_if()->service, service_error::failed);
    EXPECT_EQ(model->inspect().commands, 0);
    instance = ui.reload(instance);
    ASSERT_NE(instance.sequence, 0U);
    service->runtime = &ui;
    const auto reentered = ui.try_call(instance, "tick");
    ASSERT_NE(reentered.error_if(), nullptr);
    EXPECT_EQ(reentered.error_if()->code, script_error::service);
    EXPECT_EQ(reentered.error_if()->service, service_error::failed);
    EXPECT_EQ(model->inspect().commands, 0);
}

/// @brief Domain bindings use a checked signature and remain distinct from asynchronous requests.
TEST(script_domain_services, ValidatesArgumentsAndRoutesSynchronousResults)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    domain ui;
    ASSERT_TRUE(ui.bind_context("hud", model));
    ASSERT_TRUE(ui.register_service({"increment",
                                     {mvvm::value_type::integer},
                                     {mvvm::value_type::integer},
                                     std::make_shared<increment_service>()}));
    ASSERT_TRUE(
        ui.register_source({"main", 1, "@main.lua",
                            "return {tick=function() return native.call('increment',41) end, "
                            "bad=function() native.call('increment','bad') end}"}));
    auto first = ui.create({"main", "hud"});
    ASSERT_NE(first.sequence, 0U);
    model->begin_frame(1);
    ASSERT_TRUE(ui.begin_frame(1));
    const auto reply_1 = ui.try_call(first, "tick");
    ASSERT_TRUE(reply_1.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_1.value_if()).at(0)), 42);
    {
        const auto failure = ui.try_call(first, "bad");
        ASSERT_NE(failure.error_if(), nullptr);
        EXPECT_EQ(failure.error_if()->code, script_error::host);
    }
    const auto first_stats = ui.inspect(first);
    if (!first_stats)
    {
        FAIL() << "Expected first stats";
    }

    EXPECT_TRUE(first_stats->failed);
}
} // namespace atlas::scripting::tests
