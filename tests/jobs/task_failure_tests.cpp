/**
 * @file
 * @brief Behavioral coverage for task failure with isolated scenario ownership and cleanup.
 */

#include "job_system_fixture.hpp"

#include <atomic>

namespace atlas::jobs::tests
{
/// @brief Verify fan in reports declared dependency order after reversed completion.
TEST_F(job_system_fixture, fan_in_reports_declared_dependency_order_after_reversed_completion)
{
    auto jobs = system.dispatcher();
    auto held = jobs.run("gate", &gate,
                         [](job_context&, signal_gate*& signal)
                         {
                             signal->wait();
                         });
    EXPECT_TRUE(held.failure_name().empty());
    EXPECT_TRUE(task_handle{}.failure_name().empty());
    auto first =
        jobs.after(held, "first",
                   [](job_context&) noexcept
                   {
                       return job_result::failure(job_failure{job_errc::callback_failed, 7});
                   });
    auto second =
        jobs.try_run("second",
                     [](job_context&) noexcept
                     {
                         return job_result::failure(job_failure{job_errc::callback_failed, 2});
                     });
    auto forbidden = std::make_shared<std::atomic<int>>(0);
    auto joined = jobs.after({first, second}, "joined", forbidden,
                             [](job_context&, auto& calls)
                             {
                                 ++*calls;
                             });
    const auto reversed = second.wait_result();
    gate.open();
    ASSERT_NE(reversed.error_if(), nullptr);
    EXPECT_EQ(reversed.error_if()->detail, 2U);
    const auto blocked = joined.wait_result();
    ASSERT_NE(blocked.error_if(), nullptr);
    EXPECT_EQ(blocked.error_if()->code, job_errc::callback_failed);
    EXPECT_EQ(blocked.error_if()->origin, first.id());
    EXPECT_EQ(blocked.error_if()->detail, 7U);

    EXPECT_EQ(forbidden->load(), 0);
    EXPECT_EQ(joined.failure_name(), "first");
    EXPECT_EQ(joined.status(), job_status::skipped);
}

/// @brief Verify a parent body failure takes precedence over child failure.
TEST_F(job_system_fixture, a_parent_body_failure_takes_precedence_over_child_failure)
{
    auto root = system.dispatcher().try_run(
        "parent",
        [](job_context& context) noexcept
        {
            auto child = context
                             .try_spawn("child",
                                        [](job_context&) noexcept
                                        {
                                            return job_result::failure(
                                                job_failure{job_errc::callback_failed, 1});
                                        })
                             .admission();
            if (!child.has_value())
            {
                return child;
            }

            return job_result::failure(job_failure{job_errc::callback_failed, 2});
        });
    const auto failed = root.wait_result();
    ASSERT_NE(failed.error_if(), nullptr);
    EXPECT_EQ(root.failure_name(), "parent");
    EXPECT_EQ(failed.error_if()->code, job_errc::callback_failed);
    EXPECT_EQ(failed.error_if()->origin, root.id());
    EXPECT_EQ(failed.error_if()->detail, 2U);
    EXPECT_EQ(system.statistics().failed, 2U);
}

/// @brief Verify direct pending dependencies leave workers available for ready work.
TEST_F(job_system_fixture, direct_pending_dependencies_leave_workers_available_for_ready_work)
{
    auto jobs = system.dispatcher();
    auto held = jobs.run("held", &gate,
                         [](job_context&, signal_gate*& blocked)
                         {
                             blocked->wait();
                         });
    auto dependent = jobs.after(held, "dependent",
                                [](job_context&)
                                {
                                });
    auto observed = std::make_shared<std::promise<void>>();
    auto ready = observed->get_future();
    auto independent = jobs.run("ready", observed,
                                [](job_context&, auto& signal)
                                {
                                    signal->set_value();
                                });
    EXPECT_EQ(ready.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    EXPECT_FALSE(dependent.ready());
    gate.open();
    EXPECT_TRUE(jobs.fence("all", {dependent, independent}).wait_result().has_value());
}
} // namespace atlas::jobs::tests
