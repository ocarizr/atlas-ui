/**
 * @file
 * @brief Behavioral coverage for cancellation with isolated scenario ownership and cleanup.
 */

#include "job_system_fixture.hpp"

#include <atomic>
#include <stop_token>

namespace atlas::jobs::tests
{
/// @brief Verify pre cancelled work and its dependents never invoke callbacks.
TEST(cancellation_tests, pre_cancelled_work_and_its_dependents_never_invoke_callbacks)
{
    job_system system{1};
    std::stop_source stop;
    EXPECT_TRUE(stop.request_stop());
    EXPECT_FALSE(stop.request_stop());
    auto jobs = system.dispatcher().with_options({.cancellation = stop.get_token()});
    auto root = jobs.run("cancelled",
                         [](job_context&)
                         {
                             FAIL();
                         });
    auto next = system.dispatcher().after(root, "blocked",
                                          [](job_context&)
                                          {
                                              FAIL();
                                          });
    EXPECT_FALSE(root.wait_result().has_value());
    const auto root_result = root.outcome();
    ASSERT_NE(root_result.error_if(), nullptr);
    EXPECT_EQ(root_result.error_if()->code, job_errc::cancelled);
    EXPECT_FALSE(next.wait_result().has_value());
    EXPECT_EQ(root.status(), job_status::cancelled);
    EXPECT_EQ(next.status(), job_status::skipped);
    if (const auto observed = root.timing())
    {
        EXPECT_EQ(observed->execution.count(), 0);
    }
    else
    {
        ADD_FAILURE() << "Completed task has no timing";
    }

    EXPECT_EQ(system.statistics().cancelled, 1U);
    EXPECT_EQ(system.statistics().failed, 0U);
}

/// @brief Verify running callbacks observe requests at explicit checkpoints.
TEST_F(job_system_fixture, running_callbacks_observe_requests_at_explicit_checkpoints)
{
    std::stop_source stop;

    /// @brief Scenario state for input, isolated per test and released through RAII.
    struct input
    {
        /// @brief Scenario-owned gate used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        signal_gate* gate;
        /// @brief Scenario-owned started used to observe behavior and cleanup without sharing
        /// mutable state between tests.
        std::shared_ptr<std::promise<void>> started;
        /// @brief Scenario-owned forbidden used to observe behavior and cleanup without sharing
        /// mutable state between tests.
        std::atomic<bool>* forbidden;
    };

    auto started = std::make_shared<std::promise<void>>();
    auto ready = started->get_future();
    std::atomic<bool> forbidden{false};
    auto root = system.dispatcher()
                    .with_options({.cancellation = stop.get_token()})
                    .run("cooperative", input{&gate, started, &forbidden},
                         [](job_context& context, input& data) noexcept
                         {
                             EXPECT_FALSE(context.stop_requested());
                             data.started->set_value();
                             data.gate->wait();
                             EXPECT_TRUE(context.stop_requested());
                             auto status = context.cancellation();
                             if (status.has_value())
                             {
                                 data.forbidden->store(true);
                             }

                             return status;
                         });
    EXPECT_EQ(ready.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    stop.request_stop();
    gate.open();
    EXPECT_FALSE(root.wait_result().has_value());
    EXPECT_EQ(root.status(), job_status::cancelled);
    EXPECT_FALSE(forbidden.load());
}

/// @brief Verify normal return commits success despite a late request.
TEST_F(job_system_fixture, normal_return_commits_success_despite_a_late_request)
{
    std::stop_source stop;
    auto started = std::make_shared<std::promise<void>>();
    auto ready = started->get_future();

    /// @brief Scenario state for input, isolated per test and released through RAII.
    struct input
    {
        /// @brief Scenario-owned gate used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        signal_gate* gate;
        /// @brief Scenario-owned started used to observe behavior and cleanup without sharing
        /// mutable state between tests.
        std::shared_ptr<std::promise<void>> started;
    };

    auto root = system.dispatcher()
                    .with_options({.cancellation = stop.get_token()})
                    .run("commit", input{&gate, started},
                         [](job_context&, input& data)
                         {
                             data.started->set_value();
                             data.gate->wait();
                         });
    EXPECT_EQ(ready.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    stop.request_stop();
    gate.open();
    EXPECT_TRUE(root.wait_result().has_value());
    EXPECT_EQ(root.status(), job_status::succeeded);
}
} // namespace atlas::jobs::tests
