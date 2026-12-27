/**
 * @file
 * @brief Behavioral coverage for context dispatch with isolated scenario ownership and cleanup.
 */

#include "job_system_fixture.hpp"

#include <atomic>

namespace atlas::jobs::tests
{
/// @brief Verify failed current jobs skip context only continuations.
TEST_F(job_system_fixture, failed_current_jobs_skip_context_only_continuations)
{
    task_handle continuation;
    auto root = system.dispatcher().try_run("root", &continuation,
                                            [](job_context& context, task_handle*& output) noexcept
                                            {
                                                *output = context.continue_with("skipped",
                                                                                [](job_context&)
                                                                                {
                                                                                    FAIL();
                                                                                });
                                                return job_result::failure(
                                                    job_failure{job_errc::callback_failed, 26});
                                            });
    EXPECT_FALSE(root.wait_result().has_value());
    const auto failure = continuation.wait_result();
    ASSERT_NE(failure.error_if(), nullptr);
    EXPECT_EQ(failure.error_if()->detail, 26U);
    EXPECT_EQ(continuation.status(), job_status::skipped);
}

/// @brief Verify an independent job dispatched from a callback is not a child.
TEST_F(job_system_fixture, an_independent_job_dispatched_from_a_callback_is_not_a_child)
{
    /// @brief Scenario state for input, isolated per test and released through RAII.
    struct input
    {
        /// @brief Scenario-owned gate used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        signal_gate* gate;
        /// @brief Scenario-owned handle used to observe behavior and cleanup without sharing
        /// mutable state between tests.
        std::shared_ptr<std::promise<task_handle>> handle;
    };

    auto handle = std::make_shared<std::promise<task_handle>>();
    auto dispatched = handle->get_future();
    auto root = system.dispatcher().run("root", input{&gate, handle},
                                        [](job_context& context, input& data)
                                        {
                                            const auto dispatcher = context.dispatcher();
                                            if (!dispatcher)
                                            {
                                                ADD_FAILURE() << "Missing active dispatcher";
                                                return;
                                            }

                                            auto independent =
                                                dispatcher->run("independent", data.gate,
                                                                [](job_context&, signal_gate*& held)
                                                                {
                                                                    held->wait();
                                                                });
                                            data.handle->set_value(std::move(independent));
                                        });
    EXPECT_EQ(dispatched.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    EXPECT_TRUE(root.wait_result().has_value());
    auto independent = dispatched.get();
    EXPECT_FALSE(independent.ready());
    gate.open();
    EXPECT_TRUE(independent.wait_result().has_value());
}

/// @brief Verify a continuation waits for the current job and all its children.
TEST_F(job_system_fixture, a_continuation_waits_for_the_current_job_and_all_its_children)
{
    /// @brief Scenario state for input, isolated per test and released through RAII.
    struct input
    {
        /// @brief Scenario-owned value used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        std::shared_ptr<std::atomic<int>> value;
        /// @brief Scenario-owned next used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        std::shared_ptr<std::promise<task_handle>> next;
    };

    auto value = std::make_shared<std::atomic<int>>(0);
    auto next = std::make_shared<std::promise<task_handle>>();
    auto dispatched = next->get_future();
    auto root = system.dispatcher().run("root", input{value, next},
                                        [](job_context& context, input& data)
                                        {
                                            context.spawn("child", data.value,
                                                          [](job_context&, auto& result)
                                                          {
                                                              *result = 21;
                                                          });
                                            auto continuation = context.continue_with(
                                                "continue", data.value,
                                                [](job_context&, auto& result)
                                                {
                                                    result->store(result->load() * 2);
                                                });
                                            data.next->set_value(std::move(continuation));
                                        });
    EXPECT_TRUE(root.wait_result().has_value());
    EXPECT_TRUE(dispatched.get().wait_result().has_value());
    EXPECT_EQ(value->load(), 42);
}

/// @brief Verify a context cannot be used from another thread while its body is open.
TEST_F(job_system_fixture, a_context_cannot_be_used_from_another_thread_while_its_body_is_open)
{
    /// @brief Scenario state for input, isolated per test and released through RAII.
    struct input
    {
        /// @brief Scenario-owned gate used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        signal_gate* gate;
        /// @brief Scenario-owned context used to observe behavior and cleanup without sharing
        /// mutable state between tests.
        std::shared_ptr<std::promise<job_context>> context;
    };

    auto saved = std::make_shared<std::promise<job_context>>();
    auto available = saved->get_future();
    auto root = system.dispatcher().run("root", input{&gate, saved},
                                        [](job_context& context, input& data)
                                        {
                                            data.context->set_value(context);
                                            data.gate->wait();
                                        });
    EXPECT_EQ(available.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    auto context = available.get();
    const auto spawn = context
                           .try_spawn("wrong thread",
                                      [](job_context&)
                                      {
                                          FAIL();
                                      })
                           .admission();
    const auto continuation = context
                                  .continue_with("wrong thread",
                                                 [](job_context&)
                                                 {
                                                     FAIL();
                                                 })
                                  .admission();
    ASSERT_NE(spawn.error_if(), nullptr);
    ASSERT_NE(continuation.error_if(), nullptr);
    EXPECT_EQ(spawn.error_if()->code, job_errc::wrong_thread);
    EXPECT_EQ(continuation.error_if()->code, job_errc::wrong_thread);
    EXPECT_FALSE(context.dispatcher().has_value());
    gate.open();
    EXPECT_TRUE(root.wait_result().has_value());
}
} // namespace atlas::jobs::tests
