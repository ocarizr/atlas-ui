/**
 * @file
 * @brief Behavioral coverage for callback validation with isolated scenario ownership and cleanup.
 */

#include "job_system_fixture.hpp"

#include <thread>

namespace atlas::jobs::tests
{
namespace
{
/// @brief Rejections remain stable on observation without ever entering a mailbox.
void expect_rejected(const task_handle& task, job_errc code)
{
    const auto admission = task.admission();
    ASSERT_NE(admission.error_if(), nullptr);
    EXPECT_EQ(admission.error_if()->code, code);
    const auto replay = task.outcome();
    ASSERT_NE(replay.error_if(), nullptr);
    EXPECT_EQ(replay.error_if()->code, code);
    EXPECT_EQ(replay.error_if()->origin, 0U);
}
} // namespace

/// @brief Verify invalid and foreign sources are rejected before admission.
TEST(callback_validation_tests, invalid_and_foreign_sources_are_rejected_before_admission)
{
    job_system runtime{1};
    job_system foreign{1};
    auto source = foreign.dispatcher().run("foreign",
                                           [](job_context&)
                                           {
                                           });
    const auto forbidden = [](job_context&, const task_handle&)
    {
        FAIL();
    };
    expect_rejected(runtime.dispatcher().callbacks().on_complete({}, "invalid", forbidden),
                    job_errc::invalid_handle);
    expect_rejected(runtime.dispatcher().callbacks().on_complete(source, "foreign", forbidden),
                    job_errc::invalid_handle);
    EXPECT_EQ(runtime.statistics().submitted, 0U);
}

/// @brief Verify registration from a different thread is rejected.
TEST(callback_validation_tests, registration_from_a_different_thread_is_rejected)
{
    job_system runtime{1};
    auto jobs = runtime.dispatcher();
    auto source = jobs.run("source",
                           [](job_context&)
                           {
                           });
    {
        std::jthread other{
            [jobs, source]
            {
                expect_rejected(jobs.callbacks().on_complete(source, "wrong thread",
                                                             [](job_context&, const task_handle&)
                                                             {
                                                                 FAIL();
                                                             }),
                                job_errc::wrong_thread);
            }};
    }
    EXPECT_TRUE(source.wait_result().has_value());
    EXPECT_EQ(runtime.statistics().submitted, 1U);
}

/// @brief Verify null callbacks and empty labels are rejected.
TEST(callback_validation_tests, null_callbacks_and_empty_labels_are_rejected)
{
    job_system runtime{1};
    auto jobs = runtime.dispatcher();
    auto source = jobs.run("source",
                           [](job_context&)
                           {
                           });
    /// @brief Local type alias for function.
    using function = void (*)(job_context&, const task_handle&);
    const auto null_task =
        jobs.callbacks().on_complete(source, "null", static_cast<function>(nullptr));
    const auto null_result = null_task.outcome();
    ASSERT_NE(null_result.error_if(), nullptr);
    EXPECT_EQ(null_result.error_if()->code, job_errc::invalid_callback);
    expect_rejected(jobs.callbacks().on_complete(source, "",
                                                 [](job_context&, const task_handle&)
                                                 {
                                                 }),
                    job_errc::invalid_name);
    EXPECT_EQ(runtime.statistics().submitted, 1U);
}

/// @brief Verify callback facades do not keep destroyed pools alive.
TEST(callback_validation_tests, callback_facades_do_not_keep_destroyed_pools_alive)
{
    task_handle source;
    auto callbacks = [&]
    {
        job_system runtime{1};
        source = runtime.dispatcher().run("source",
                                          [](job_context&)
                                          {
                                          });
        return runtime.dispatcher().callbacks();
    }();
    expect_rejected(callbacks.on_complete(source, "late",
                                          [](job_context&, const task_handle&)
                                          {
                                          }),
                    job_errc::stopped);
}

/// @brief Verify callbacks cannot reenter waits pumping or shutdown.
TEST(callback_validation_tests, callbacks_cannot_reenter_waits_pumping_or_shutdown)
{
    job_system runtime{1};
    auto jobs = runtime.dispatcher();
    auto source = jobs.run("source",
                           [](job_context&)
                           {
                           });
    auto notification = jobs.callbacks().on_complete(
        source, "reentrancy", &runtime,
        [](job_context&, const task_handle& result, job_system*& pool)
        {
            const auto refused = result.wait_result();
            ASSERT_NE(refused.error_if(), nullptr);
            EXPECT_EQ(refused.error_if()->code, job_errc::wrong_thread);
            const auto idle = pool->try_wait_idle();
            const auto stop = pool->try_shutdown();
            ASSERT_NE(idle.error_if(), nullptr);
            ASSERT_NE(stop.error_if(), nullptr);
            EXPECT_EQ(idle.error_if()->code, job_errc::wrong_thread);
            EXPECT_EQ(stop.error_if()->code, job_errc::wrong_thread);
            const auto dispatched = pool->try_dispatch_callbacks();
            ASSERT_NE(dispatched.error_if(), nullptr);
            EXPECT_EQ(dispatched.error_if()->code, job_errc::wrong_thread);
        });
    EXPECT_TRUE(notification.wait_result().has_value());
}

/// @brief Verify worker callbacks cannot resurrect an unrelated completed scope.
TEST(callback_validation_tests, worker_callbacks_cannot_resurrect_an_unrelated_completed_scope)
{
    job_system runtime{1};
    task_handle child;
    auto jobs = runtime.dispatcher();
    EXPECT_TRUE(jobs.run("first parent", &child,
                         [](job_context& context, task_handle*& output)
                         {
                             *output = context.spawn("child",
                                                     [](job_context&)
                                                     {
                                                     });
                         })
                    .wait_result()
                    .has_value());
    auto next = jobs.run(
        "other parent", child,
        [](job_context& context, task_handle& source)
        {
            expect_rejected(context.callbacks().on_complete(source, "late",
                                                            [](job_context&, const task_handle&)
                                                            {
                                                                FAIL();
                                                            }),
                            job_errc::wrong_thread);
        });
    EXPECT_TRUE(next.wait_result().has_value());
    EXPECT_EQ(runtime.statistics().submitted, 3U);
}

/// @brief Verify invalid events and registration after shutdown are rejected.
TEST(callback_validation_tests, invalid_events_and_registration_after_shutdown_are_rejected)
{
    job_system runtime{1};
    auto jobs = runtime.dispatcher();
    auto source = jobs.run("source",
                           [](job_context&)
                           {
                           });
    // Deliberately construct invalid event input to exercise the public guard.
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    const auto invalid = static_cast<completion_event>(5);
    const auto event_task = jobs.callbacks().on(invalid, source, "invalid event",
                                                [](job_context&, const task_handle&)
                                                {
                                                });
    const auto event_result = event_task.outcome();
    ASSERT_NE(event_result.error_if(), nullptr);
    EXPECT_EQ(event_result.error_if()->code, job_errc::invalid_event);
    runtime.shutdown();
    expect_rejected(jobs.callbacks().on_complete(source, "late",
                                                 [](job_context&, const task_handle&)
                                                 {
                                                 }),
                    job_errc::stopped);
    EXPECT_EQ(runtime.statistics().submitted, 1U);
}

/// @brief Verify self completion observers are independent continuations.
TEST(callback_validation_tests, self_completion_observers_are_independent_continuations)
{
    job_system runtime{1};
    auto jobs = runtime.dispatcher();
    auto source = jobs.run("source",
                           [](job_context&)
                           {
                           });
    auto self = std::make_shared<task_handle>();
    auto next = std::make_shared<task_handle>();
    int calls = 0;

    /// @brief Scenario state for input, isolated per test and released through RAII.
    struct input
    {
        /// @brief Scenario-owned self used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        std::shared_ptr<task_handle> self;
        /// @brief Scenario-owned next used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        std::shared_ptr<task_handle> next;
        /// @brief Scenario-owned calls used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        int* calls;
    };

    *self = jobs.callbacks().on_complete(
        source, "self", input{self, next, &calls},
        [](job_context& context, const task_handle&, input& data)
        {
            *data.next = context.callbacks().on_complete(
                *data.self, "next", data.calls,
                [](job_context&, const task_handle& result, int*& value)
                {
                    EXPECT_EQ(result.status(), job_status::succeeded);
                    ++*value;
                });
        });
    EXPECT_TRUE(self->wait_result().has_value());
    EXPECT_TRUE(next->wait_result().has_value());
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(runtime.statistics().submitted, 3U);
}
} // namespace atlas::jobs::tests
