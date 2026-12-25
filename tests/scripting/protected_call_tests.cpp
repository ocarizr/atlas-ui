/** @file @brief Typed faults isolate one producer on a shared physical Lua stack. */
#include "counting_resource.hpp"
#include <atlas/scripting/domain.hpp>
#include <gtest/gtest.h>

namespace atlas::scripting::tests
{
namespace
{
/// @brief Route Lua admission through the same storage budget as the PMR fixture.
session_limits storage_limits(const std::shared_ptr<mvvm::benchmarks::counting_resource>& resource)
{
    session_limits limits;
    limits.admit_storage = [resource](std::size_t bytes)
    {
        return resource->admit(bytes);
    };
    return limits;
}

/// @brief Refusing the first state allocation never publishes a partial registration.
TEST(protected_load, RefusedStateCreationCanBeRetriedOnTheSameDomain)
{
    auto resource = std::make_shared<mvvm::benchmarks::counting_resource>();
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    domain scripts{storage_limits(resource), resource};
    ASSERT_TRUE(scripts.bind_context("view", model));
    ASSERT_TRUE(scripts.register_source({"main", 1, "@main.lua", "return {}"}));
    resource->reject = true;
    const auto failed = scripts.try_create({"main", "view"});
    resource->reject = false;
    ASSERT_NE(failed.error_if(), nullptr);
    EXPECT_EQ(failed.error_if()->code, script_error::memory);
    EXPECT_EQ(scripts.inspect().instances, 0);
    EXPECT_EQ(scripts.inspect().interpreters, 0);
    EXPECT_TRUE(scripts.try_create({"main", "view"}).has_value());
    ASSERT_TRUE(scripts.shutdown());
    EXPECT_EQ(resource->live_bytes, 0);
}

/// @brief A compiler failure under a fixed memory cap must retain the installed generation.
TEST(protected_load, CompilerAllocationFailureRetainsPriorSession)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    session_limits limits;
    limits.max_memory_bytes = 65536;
    session behavior{model, limits};
    ASSERT_TRUE(behavior.try_load("return {tick=function() return true end}").has_value());
    const auto denied = behavior.try_load("local s='" + std::string(80000, 'x') + "';return {}");
    ASSERT_NE(denied.error_if(), nullptr);
    EXPECT_EQ(denied.error_if()->code, script_error::memory);
    model->begin_frame(1);
    ASSERT_TRUE(behavior.begin_frame(1));
    const auto success = behavior.try_call("tick");
    ASSERT_NE(success.value_if(), nullptr);
    EXPECT_EQ(*success.value_if(), (std::vector<mvvm::value>{true}));
}

/// @brief A failure after host demands must discard the entire uncommitted batch.
class rejecting_service final : public synchronous_service
{
  public:
    int calls = 0; ///< Count actual service invocations across retries.

    service_result invoke(std::span<const mvvm::value>) override
    {
        ++calls;
        return service_result::failure(service_error::capacity);
    } ///< Deliberately refuse without producing results.
};

/// @brief All faults run against a real second generation and a separately owned model.
class protected_domain : public ::testing::Test
{
  protected:
    std::shared_ptr<mvvm::benchmarks::counting_resource> resource =
        std::make_shared<mvvm::benchmarks::counting_resource>(); ///< PMR failure switch.
    std::shared_ptr<mvvm::view_model> model = std::make_shared<mvvm::view_model>(
        mvvm::compile({"state", {{"count", std::int64_t{0}}}})); ///< Failing producer.
    std::shared_ptr<mvvm::view_model> other =
        std::make_shared<mvvm::view_model>(mvvm::compile({"other"})); ///< Surviving producer.
    std::shared_ptr<rejecting_service> service =
        std::make_shared<rejecting_service>();          ///< Domain capability.
    domain scripts{storage_limits(resource), resource}; ///< Interpreter under test.
    instance_handle target, sibling;                    ///< Exact initial generations.

    void SetUp() override
    {
        ASSERT_TRUE(scripts.bind_context("target", model));
        ASSERT_TRUE(scripts.bind_context("sibling", other));
        ASSERT_TRUE(scripts.register_service({"reject", {}, {}, service}));
        ASSERT_TRUE(scripts.register_source({"main", 1, "@main.lua", R"(
            local count=model.field("count")
            local function stage()
                model.set(count, 9)
                model.request("never")
                model.subscribe(count, "changed")
            end
            return {
                changed=function() error("unexpected observer") end,
                reject=function() stage() native.call("reject") end,
                loop=function() stage() while true do end end,
                fail=function() stage() error("script instruction budget exhausted") end,
                invalid=function() stage() model.set(-1, true) end,
                allocate=function() stage() return string.rep("x", 5000) end,
                read=function() return model.get(count) end
            }
        )"}));
        ASSERT_TRUE(scripts.register_source(
            {"other", 1, "@other.lua",
             "local n=0; return {tick=function() n=n+1;return n,true end}"}));
        target = scripts.create({"main", "target"});
        ASSERT_NE(target.sequence, 0U);
        sibling = scripts.create({"other", "sibling"});
        ASSERT_NE(sibling.sequence, 0U);
        model->begin_frame(1);
        other->begin_frame(1);
        ASSERT_TRUE(scripts.begin_frame(1));
    } ///< Independent domain and resources for each case.

    void TearDown() override
    {
        ASSERT_TRUE(scripts.shutdown());
        EXPECT_EQ(resource->live_bytes, 0);
    } ///< No VM roots survive shutdown.
};

/// @brief Each fault origin is selected by status and must resist forged Lua error text.
struct call_case
{
    const char* handler; ///< Faulting handler.
    script_error code;   ///< Expected fault origin.
};

/// @brief Reuse the same producer, frame, and isolation checks for every error origin.
class protected_call : public protected_domain, public ::testing::WithParamInterface<call_case>
{
};

/// @brief No uncommitted output or stale hook may reach a subsequent sibling call.
TEST_P(protected_call, DiscardsDemandsAndRestoresSharedStack)
{
    const auto fault = GetParam();
    resource->reject = fault.code == script_error::memory;
    const auto call = scripts.try_call(target, fault.handler);
    resource->reject = false;
    ASSERT_NE(call.error_if(), nullptr);
    EXPECT_EQ(call.error_if()->code, fault.code);
    if (fault.code == script_error::service)
    {
        EXPECT_EQ(call.error_if()->service, service_error::capacity);
    }

    const auto target_stats = scripts.inspect(target);
    if (!target_stats)
    {
        FAIL() << "Expected target stats";
    }

    EXPECT_TRUE(target_stats->failed);
    EXPECT_EQ(target_stats->pending_work, 0);
    EXPECT_EQ(model->inspect().commands, 0);
    ASSERT_TRUE(scripts.set_enabled(target, false));
    ASSERT_TRUE(scripts.synchronize());
    const auto result = scripts.try_call(sibling, "tick");
    ASSERT_NE(result.value_if(), nullptr);
    EXPECT_EQ(*result.value_if(), (std::vector<mvvm::value>{std::int64_t{1}, true}));
    const auto sibling_stats = scripts.inspect(sibling);
    if (!sibling_stats)
    {
        FAIL() << "Expected sibling stats";
    }

    EXPECT_FALSE(sibling_stats->failed);
}

INSTANTIATE_TEST_SUITE_P(causes, protected_call,
                         ::testing::Values(call_case{"reject", script_error::service},
                                           call_case{"loop", script_error::instruction_limit},
                                           call_case{"fail", script_error::lua},
                                           call_case{"invalid", script_error::host},
                                           call_case{"allocate", script_error::memory}),
                         [](const auto& info)
                         {
                             return info.param.handler;
                         });

/// @brief Syntax and allocation failures leave the original handle valid until replacement.
TEST_F(protected_domain, FailedCandidateKeepsOldGenerationAndDoesNotPoisonLaterReload)
{
    ASSERT_TRUE(scripts.register_source({"main", 2, "@main.lua", "return {"}));
    const auto syntax = scripts.try_reload(target);
    ASSERT_NE(syntax.error_if(), nullptr);
    EXPECT_EQ(syntax.error_if()->code, script_error::lua);
    ASSERT_TRUE(
        scripts.register_source({"main", 3, "@main.lua", "return {read=function() return 7 end}"}));
    resource->reject = true;
    const auto denied = scripts.try_reload(target);
    resource->reject = false;
    ASSERT_NE(denied.error_if(), nullptr);
    EXPECT_EQ(denied.error_if()->code, script_error::memory);
    const auto reply_1 = scripts.try_call(target, "read");
    ASSERT_TRUE(reply_1.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_1.value_if()).at(0)), 0);
    const auto fresh = scripts.try_reload(target);
    ASSERT_NE(fresh.value_if(), nullptr);
    const auto reply_2 = scripts.try_call(*fresh.value_if(), "read");
    ASSERT_TRUE(reply_2.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_2.value_if()).at(0)), 7);
    EXPECT_FALSE(scripts.try_call(target, "read").has_value());
}

/// @brief Losing the destination releases its last model reference and skips pending messages.
TEST_F(protected_domain, ConsumesFailedMessageOnceAndDropsRetiredContextBeforeResuming)
{
    ASSERT_TRUE(scripts.enqueue({target, 1, 1, "reject", {}}).has_value());
    ASSERT_TRUE(scripts.enqueue({target, 2, 1, "reject", {}}).has_value());
    ASSERT_TRUE(scripts.enqueue({sibling, 3, 1, "tick", {}}).has_value());
    const auto first = scripts.try_deliver_messages();
    ASSERT_NE(first.error_if(), nullptr);
    EXPECT_EQ(first.error_if()->code, script_error::service);
    EXPECT_EQ(model->inspect().commands, 0);
    std::weak_ptr<mvvm::view_model> retired = model;
    ASSERT_TRUE(scripts.release_context("target"));
    model.reset();
    EXPECT_TRUE(retired.expired());
    EXPECT_TRUE(scripts.try_deliver_messages().has_value());
    EXPECT_EQ(service->calls, 1);
    const auto reply_3 = scripts.try_call(sibling, "tick");
    ASSERT_TRUE(reply_3.has_value());
    EXPECT_EQ(std::get<std::int64_t>((*reply_3.value_if()).at(0)), 2);
}
} // namespace
} // namespace atlas::scripting::tests
