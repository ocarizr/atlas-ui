/**
 * @file
 * @brief Behavioral coverage for cancellation lifecycle with isolated scenario ownership and
 * cleanup.
 */

#include "job_system_fixture.hpp"

#include <optional>
#include <stop_token>
#include <thread>

namespace atlas::jobs::tests
{
/// @brief Verify cancellation of pending work preserves prerequisite lifetimes.
TEST_F(job_system_fixture, cancellation_of_pending_work_preserves_prerequisite_lifetimes)
{
    std::stop_source stop;
    auto alive = std::make_shared<int>(42);
    std::weak_ptr<int> lifetime = alive;
    auto held = system.dispatcher().run("prerequisite", &gate,
                                        [](job_context&, signal_gate*& signal)
                                        {
                                            signal->wait();
                                        });
    auto next = system.dispatcher()
                    .with_options({.cancellation = stop.get_token()})
                    .after(held, "cancelled pending", std::move(alive),
                           [](job_context&, std::shared_ptr<int>&)
                           {
                               FAIL();
                           });
    stop.request_stop();
    EXPECT_FALSE(next.ready());
    EXPECT_FALSE(lifetime.expired());
    gate.open();
    EXPECT_FALSE(next.wait_result().has_value());
    EXPECT_EQ(next.status(), job_status::cancelled);
    EXPECT_TRUE(lifetime.expired());
}

/// @brief Verify stop then shutdown drains cancelled children and releases the pool.
TEST_F(job_system_fixture, stop_then_shutdown_drains_cancelled_children_and_releases_the_pool)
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
                    .run("running", input{&gate, started},
                         [](job_context& context, input& data) noexcept
                         {
                             data.started->set_value();
                             data.gate->wait();
                             context.spawn("cancelled child",
                                           [](job_context&)
                                           {
                                               FAIL();
                                           });
                             return context.cancellation();
                         });
    EXPECT_EQ(ready.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    stop.request_stop();
    std::jthread stopping{[this]
                          {
                              system.shutdown();
                          }};
    gate.open();
    stopping.join();
    EXPECT_FALSE(root.wait_result().has_value());
    EXPECT_EQ(root.status(), job_status::cancelled);
    const auto report = system.statistics();
    EXPECT_EQ(report.submitted, report.completed);
    EXPECT_EQ(report.cancelled, 2U);
    EXPECT_EQ(report.queued + report.running + report.waiting, 0U);
    const auto refused = system.dispatcher()
                             .try_run("late",
                                      [](job_context&)
                                      {
                                          FAIL();
                                      })
                             .admission();
    ASSERT_NE(refused.error_if(), nullptr);
    EXPECT_EQ(refused.error_if()->code, job_errc::stopped);
}

/// @brief Verify completed cancellation and policy outlive the pool.
TEST(cancellation_lifecycle_tests, completed_cancellation_and_policy_outlive_the_pool)
{
    std::stop_source stop;
    stop.request_stop();
    task_handle completed;
    {
        job_system system{1};
        completed = system.dispatcher()
                        .with_options({job_priority::background, stop.get_token()})
                        .run("cancelled",
                             [](job_context&)
                             {
                                 FAIL();
                             });
    }
    EXPECT_TRUE(completed.ready());
    EXPECT_EQ(completed.priority(), job_priority::background);
    EXPECT_FALSE(completed.wait_result().has_value());
    const auto completed_result = completed.outcome();
    ASSERT_NE(completed_result.error_if(), nullptr);
    EXPECT_EQ(completed_result.error_if()->code, job_errc::cancelled);
    EXPECT_FALSE(task_handle{}.priority().has_value());
}

/// @brief Verify cancellation observation requires the originating callback.
TEST(cancellation_lifecycle_tests, cancellation_observation_requires_the_originating_callback)
{
    job_system system{1};
    std::optional<job_context> escaped;
    EXPECT_TRUE(system.dispatcher()
                    .run("save", &escaped,
                         [](job_context& context, std::optional<job_context>*& output)
                         {
                             EXPECT_FALSE(context.stop_requested());
                             EXPECT_TRUE(context.cancellation().has_value());
                             output->emplace(context);
                         })
                    .wait_result()
                    .has_value());
    if (escaped.has_value())
    {
        const auto& saved = *escaped;
        const auto refused = saved.cancellation();
        ASSERT_NE(refused.error_if(), nullptr);
        EXPECT_EQ(refused.error_if()->code, job_errc::wrong_thread);
        EXPECT_FALSE(saved.priority().has_value());
    }
    else
    {
        FAIL() << "The callback did not save its context";
    }
}

#if ATLAS_JOBS_SANITIZER
/// @brief Verify cancellation does not mask an escaped access guard.
TEST(cancellation_lifecycle_tests, cancellation_does_not_mask_an_escaped_access_guard)
{
    job_system system{1};
    int value = 0;
    std::optional<access_guard> escaped;

    /// @brief Scenario state for input, isolated per test and released through RAII.
    struct input
    {
        /// @brief Scenario-owned value used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        int* value;
        /// @brief Scenario-owned escaped used to observe behavior and cleanup without sharing
        /// mutable state between tests.
        std::optional<access_guard>* escaped;
    };

    auto root =
        system.dispatcher().run("unsafe cancellation", input{&value, &escaped},
                                [](job_context& context, input& data) noexcept
                                {
                                    auto access =
                                        context.try_access(write_access(std::span{data.value, 1}));
                                    if (const auto* error = access.error_if())
                                    {
                                        return job_result::failure(*error);
                                    }

                                    data.escaped->emplace(std::move(*access.value_if()));
                                    return job_result::failure(job_failure{job_errc::cancelled});
                                });
    EXPECT_FALSE(root.wait_result().has_value());
    EXPECT_EQ(root.status(), job_status::failed);
    const auto root_result = root.outcome();
    ASSERT_NE(root_result.error_if(), nullptr);
    EXPECT_EQ(root_result.error_if()->code, job_errc::ownership_violation);
    escaped.reset();
}
#endif
} // namespace atlas::jobs::tests
