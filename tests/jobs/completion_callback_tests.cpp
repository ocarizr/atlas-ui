/**
 * @file
 * @brief Behavioral coverage for completion callback with isolated scenario ownership and cleanup.
 */

#include "job_system_fixture.hpp"

#include <array>
#include <thread>
#include <vector>

namespace atlas::jobs::tests
{
/// @brief Scenario state for callback cleanup tests, isolated per test and released through RAII.
class callback_cleanup_tests : public testing::TestWithParam<bool>
{
};

/// @brief Verify completed handles do not retain listener owned input.
TEST_P(callback_cleanup_tests, completed_handles_do_not_retain_listener_owned_input)
{
    job_system system{1};
    auto jobs = system.dispatcher();
    auto source = jobs.run("source",
                           [](job_context&)
                           {
                           });
    auto token = std::make_shared<int>(42);
    std::weak_ptr<int> lifetime = token;

    /// @brief Scenario state for input, isolated per test and released through RAII.
    struct input
    {
        /// @brief Scenario-owned token used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        std::shared_ptr<int> token;
        /// @brief Scenario-owned fail used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        bool fail;
    };

    auto notification = jobs.callbacks().on_complete(
        source, "listener", input{std::move(token), GetParam()},
        [](job_context&, const task_handle&, input& data) noexcept
        {
            if (*data.token != 42 || data.fail)
            {
                return job_result::failure(job_failure{job_errc::callback_failed,
                                                       static_cast<std::uint32_t>(*data.token)});
            }

            return job_result::success();
        });
    const auto result = notification.wait_result();
    EXPECT_EQ(result.has_value(), !GetParam());
    if (GetParam())
    {
        ASSERT_NE(result.error_if(), nullptr);
        EXPECT_EQ(result.error_if()->detail, 42U);
    }

    EXPECT_TRUE(lifetime.expired());
}

INSTANTIATE_TEST_SUITE_P(outcomes, callback_cleanup_tests, testing::Bool());

/// @brief Verify rejected registration releases listener owned input.
TEST(completion_callback_tests, rejected_registration_releases_listener_owned_input)
{
    job_system system{1};
    auto token = std::make_shared<int>(42);
    std::weak_ptr<int> lifetime = token;
    const auto rejected = system.dispatcher().callbacks().on_complete(
        {}, "invalid", std::move(token),
        [](job_context&, const task_handle&, std::shared_ptr<int>&)
        {
            FAIL();
        });
    const auto admission = rejected.admission();
    ASSERT_NE(admission.error_if(), nullptr);
    EXPECT_EQ(admission.error_if()->code, job_errc::invalid_handle);
    EXPECT_TRUE(lifetime.expired());
    EXPECT_EQ(system.statistics().submitted, 0U);
}

/// @brief Verify completed roots deliver once on the submitting thread.
TEST(completion_callback_tests, completed_roots_deliver_once_on_the_submitting_thread)
{
    job_system system{2};
    const auto owner = std::this_thread::get_id();
    auto jobs = system.dispatcher();
    auto work = jobs.run("source",
                         [](job_context&)
                         {
                         });
    EXPECT_TRUE(work.wait_result().has_value());

    /// @brief Scenario state for input, isolated per test and released through RAII.
    struct input
    {
        /// @brief Scenario-owned owner used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        std::thread::id owner;
        /// @brief Scenario-owned count used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        int* count;
    };

    int calls = 0;
    auto notification =
        jobs.callbacks().on_complete(work, "complete", input{owner, &calls},
                                     [](job_context&, const task_handle& result, input& data)
                                     {
                                         EXPECT_EQ(std::this_thread::get_id(), data.owner);
                                         EXPECT_EQ(result.status(), job_status::succeeded);
                                         ++*data.count;
                                     });
    EXPECT_EQ(calls, 0);
    EXPECT_TRUE(notification.wait_result().has_value());
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(system.dispatch_callbacks(), 0U);
}

/// @brief Verify outcome filters and complete observe original results.
TEST(completion_callback_tests, outcome_filters_and_complete_observe_original_results)
{
    job_system system{2};
    auto jobs = system.dispatcher();
    auto callbacks = jobs.callbacks();
    std::array<int, 5> calls{};
    const auto increment = [](job_context&, const task_handle&, int*& count)
    {
        ++*count;
    };
    auto failed =
        jobs.run("failure",
                 [](job_context&) noexcept
                 {
                     return job_result::failure(job_failure{job_errc::callback_failed, 89});
                 });
    auto cancelled = jobs.run("cancelled",
                              [](job_context&) noexcept
                              {
                                  return job_result::failure(job_failure{job_errc::cancelled});
                              });
    auto skipped = jobs.after(failed, "skipped",
                              [](job_context&)
                              {
                                  FAIL();
                              });
    auto done = callbacks.on_complete(failed, "complete", &calls[0], increment);
    callbacks.on_failure(failed, "failure", &calls[1], increment);
    callbacks.on_cancelled(cancelled, "cancelled", &calls[2], increment);
    callbacks.on_skipped(skipped, "skipped", &calls[3], increment);
    callbacks.on_success(failed, "wrong outcome", &calls[4], increment);
    system.wait_idle();
    EXPECT_EQ(calls, (std::array<int, 5>{1, 1, 1, 1, 0}));
    EXPECT_EQ(done.status(), job_status::succeeded);
    EXPECT_EQ(failed.status(), job_status::failed);
    const auto failed_result = failed.outcome();
    ASSERT_NE(failed_result.error_if(), nullptr);
    EXPECT_EQ(failed_result.error_if()->code, job_errc::callback_failed);
    EXPECT_EQ(failed_result.error_if()->detail, 89U);
}

/// @brief Verify a failed listener does not suppress other listeners.
TEST(completion_callback_tests, a_failed_listener_does_not_suppress_other_listeners)
{
    job_system system{1};
    auto jobs = system.dispatcher();
    auto work = jobs.run("source",
                         [](job_context&)
                         {
                         });
    auto failed = jobs.callbacks().on_complete(work, "broken listener",
                                               [](job_context&, const task_handle&) noexcept
                                               {
                                                   return job_result::failure(
                                                       job_failure{job_errc::callback_failed, 42});
                                               });
    int calls = 0;
    auto done = jobs.callbacks().on_success(work, "other listener", &calls,
                                            [](job_context&, const task_handle&, int*& result)
                                            {
                                                ++*result;
                                            });
    EXPECT_TRUE(done.wait_result().has_value());
    EXPECT_EQ(calls, 1);
    EXPECT_FALSE(failed.wait_result().has_value());
    const auto failed_result = failed.outcome();
    ASSERT_NE(failed_result.error_if(), nullptr);
    EXPECT_EQ(failed_result.error_if()->code, job_errc::callback_failed);
    EXPECT_EQ(failed_result.error_if()->detail, 42U);
    EXPECT_EQ(work.status(), job_status::succeeded);
}

/// @brief Verify caller notifications join children and nested caller listeners.
TEST(completion_callback_tests, caller_notifications_join_children_and_nested_caller_listeners)
{
    job_system system{2};
    auto jobs = system.dispatcher();
    auto source = jobs.run("source",
                           [](job_context&)
                           {
                           });
    auto result = std::make_shared<int>(0);
    auto notification = jobs.callbacks().on_complete(
        source, "outer", result,
        [](job_context& context, const task_handle&, std::shared_ptr<int>& value)
        {
            auto child = context.spawn("calculate", value,
                                       [](job_context& inner, std::shared_ptr<int>& output)
                                       {
                                           auto access = inner.try_access(
                                               write_access(std::span{output.get(), 1}));
                                           ASSERT_TRUE(access.has_value());
                                           *output = 42;
                                       });
            context.callbacks().on_complete(
                child, "inner", value,
                [](job_context& inner, const task_handle&, std::shared_ptr<int>& output)
                {
                    auto access = inner.try_access(write_access(std::span{output.get(), 1}));
                    ASSERT_TRUE(access.has_value());
                    ++*output;
                });
        });
    EXPECT_TRUE(notification.wait_result().has_value());
    EXPECT_EQ(*result, 43);
    EXPECT_EQ(system.statistics().caller_dispatched, 2U);
}
} // namespace atlas::jobs::tests
