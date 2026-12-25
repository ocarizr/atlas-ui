/**
 * @file
 * @brief Behavioral coverage for lifecycle with isolated scenario ownership and cleanup.
 */

#include "job_system_fixture.hpp"
#include <atlas/jobs/execution.hpp>

#include <atomic>
#include <thread>

namespace atlas::jobs::tests
{
/// @brief Inline notifications must restore the outer restriction before returning to their caller.
TEST(execution_context_tests, nested_notification_scopes_restore_coordinator_permission)
{
    ASSERT_TRUE(is_coordinator_thread());
    {
        const nonblocking_scope outer;
        EXPECT_FALSE(is_coordinator_thread());
        {
            const nonblocking_scope inner;
            EXPECT_FALSE(is_coordinator_thread());
        }
        EXPECT_FALSE(is_coordinator_thread());
    }
    EXPECT_TRUE(is_coordinator_thread());
}

/// @brief Adapters can validate a coordinator before accepting borrowed work that requires a join.
TEST(execution_context_tests, preflight_rejects_workers_and_accepts_coordinators)
{
    EXPECT_TRUE(is_coordinator_thread());
    job_system system{1};
    auto task = system.dispatcher().run("preflight",
                                        [](job_context&)
                                        {
                                            EXPECT_FALSE(is_coordinator_thread());
                                        });
    EXPECT_TRUE(task.wait_result().has_value());
    EXPECT_TRUE(is_coordinator_thread());
}

/// @brief Verify shutdown drains accepted jobs and rejects new work.
TEST_F(job_system_fixture, shutdown_drains_accepted_jobs_and_rejects_new_work)
{
    std::atomic<int> executed{0};
    for (int index = 0; index < 64; ++index)
    {
        system.submit(
            [&]
            {
                ++executed;
            });
    }

    system.shutdown();
    EXPECT_EQ(executed.load(), 64);
    const auto stopped = system
                             .submit(
                                 []
                                 {
                                 })
                             .admission();
    ASSERT_NE(stopped.error_if(), nullptr);
    EXPECT_EQ(stopped.error_if()->code, job_errc::stopped);
    EXPECT_TRUE(system.try_shutdown().has_value());
    const auto statistics = system.statistics();
    EXPECT_EQ(statistics.submitted, statistics.completed);
    EXPECT_EQ(statistics.queued, 0U);
    EXPECT_EQ(statistics.running, 0U);
}

/// @brief Verify destruction drains outstanding work.
TEST(job_system_lifecycle_tests, destruction_drains_outstanding_work)
{
    std::atomic<int> executed{0};
    {
        job_system system{2};
        for (int index = 0; index < 32; ++index)
        {
            system.submit(
                [&]
                {
                    ++executed;
                });
        }
    }
    EXPECT_EQ(executed.load(), 32);
}

/// @brief Verify completion handles can be observed more than once.
TEST_F(job_system_fixture, completion_handles_can_be_observed_more_than_once)
{
    const auto job = system.submit(
        []
        {
        });
    EXPECT_TRUE(system.wait_result(job).has_value());
    EXPECT_TRUE(system.wait_result(job).has_value());
}

/// @brief Verify concurrent coordinator shutdown calls are serialized.
TEST_F(job_system_fixture, concurrent_coordinator_shutdown_calls_are_serialized)
{
    std::atomic<int> executed{0};
    for (int index = 0; index < 64; ++index)
    {
        system.submit(
            [&]
            {
                ++executed;
            });
    }

    {
        std::jthread first{[&]
                           {
                               system.shutdown();
                           }};
        std::jthread second{[&]
                            {
                                system.shutdown();
                            }};
    }
    EXPECT_EQ(executed.load(), 64);
}
} // namespace atlas::jobs::tests
