/**
 * @file
 * @brief Saturated scope joins, notifications, cancellation and shutdown.
 */

#include "job_system_fixture.hpp"

#include <array>

namespace atlas::jobs::tests
{
/// @brief Partial range admission joins every accepted chunk before reporting overload.
TEST(admission_scope_tests, saturated_range_joins_accepted_chunks)
{
    job_system_options options;
    options.max_admission_records = 5;
    job_system system{options};
    std::array<int, 8> values{};
    auto range = system.dispatcher().parallel_for("range", std::span<int>{values}, 1,
                                                  [](job_context&, std::span<int> chunk)
                                                  {
                                                      ++chunk.front();
                                                  });
    EXPECT_FALSE(range.wait_result().has_value());
    const auto range_result = range.outcome();
    ASSERT_NE(range_result.error_if(), nullptr);
    EXPECT_EQ(range_result.error_if()->code, job_errc::capacity_exceeded);
    EXPECT_EQ(system.statistics().admission_rejected, 1U);
    EXPECT_EQ(values, (std::array<int, 8>{1, 1, 0, 0, 0, 0, 0, 0}));
    system.wait_idle();
    EXPECT_EQ(system.statistics().completed, 3U);
    EXPECT_EQ(system.statistics().admission_peak, 5U);
    range = {};
    EXPECT_EQ(system.statistics().admission_records, 0U);
}

/// @brief Nested producers fail immediately and keep accepted descendants joined on one worker.
TEST(admission_scope_tests, nested_fan_out_drains_at_capacity)
{
    job_system_options options;
    options.max_admission_records = 5;
    job_system system{options};
    std::atomic<int> calls{0};
    auto root = system.dispatcher().try_run(
        "root", &calls,
        [](job_context& context, auto& count) noexcept
        {
            return context
                .try_spawn("child", count,
                           [](job_context& child, auto& result) noexcept
                           {
                               auto first = child.try_spawn("accepted", result,
                                                            [](job_context&, auto& value)
                                                            {
                                                                ++*value;
                                                            });
                               if (!first.admission().has_value())
                               {
                                   return first.admission();
                               }

                               return child
                                   .try_spawn("rejected", result,
                                              [](job_context&, auto&)
                                              {
                                                  FAIL();
                                              })
                                   .admission();
                           })
                .admission();
        });
    const auto root_result = root.wait_result();
    ASSERT_NE(root_result.error_if(), nullptr);
    EXPECT_EQ(root_result.error_if()->code, job_errc::capacity_exceeded);
    EXPECT_EQ(system.statistics().admission_rejected, 1U);
    EXPECT_EQ(calls.load(), 1);
    system.wait_idle();
    EXPECT_EQ(system.statistics().completed, 3U);
    root = {};
    EXPECT_EQ(system.statistics().admission_records, 0U);
}

/// @brief Notifications and continuations require task plus source-edge capacity.
TEST(admission_scope_tests, callbacks_and_continuations_share_capacity)
{
    job_system_options options;
    options.max_admission_records = 3;
    job_system system{options};
    auto source = system.dispatcher().fence("source", {});
    int delivered = 0;
    auto callback = system.dispatcher().callbacks().on_complete(
        source, "notification", &delivered,
        [](job_context&, const task_handle&, int*& count)
        {
            ++*count;
        });
    const auto refused = system.dispatcher().callbacks().on_complete(
        source, "dropped",
        [](job_context&, const task_handle&)
        {
            ADD_FAILURE() << "Rejected callback entered the mailbox";
        });
    const auto cause = refused.admission();
    ASSERT_NE(cause.error_if(), nullptr);
    EXPECT_EQ(cause.error_if()->code, job_errc::capacity_exceeded);
    EXPECT_EQ(system.statistics().submitted, 2U);
    const auto rejected = system.dispatcher()
                              .try_after(source, "rejected",
                                         [](job_context&)
                                         {
                                         })
                              .admission();
    ASSERT_NE(rejected.error_if(), nullptr);
    EXPECT_EQ(rejected.error_if()->code, job_errc::capacity_exceeded);
    EXPECT_TRUE(callback.wait_result().has_value());
    EXPECT_EQ(delivered, 1);
    system.wait_idle();
    EXPECT_EQ(system.statistics().admission_records, 3U);
    callback = {};
    auto next = system.dispatcher().after(source, "recovered",
                                          [](job_context&)
                                          {
                                          });
    EXPECT_TRUE(next.wait_result().has_value());
}

/// @brief Saturated pre-cancelled tasks still publish outcomes and release rejected payloads.
TEST(admission_scope_tests, cancellation_and_rejected_payload_cleanup)
{
    job_system_options options;
    options.max_admission_records = 1;
    job_system system{options};
    std::stop_source stop;
    stop.request_stop();
    auto cancelled = system.dispatcher()
                         .with_options({.cancellation = stop.get_token()})
                         .run("cancelled",
                              [](job_context&)
                              {
                                  FAIL();
                              });
    EXPECT_FALSE(cancelled.wait_result().has_value());
    EXPECT_EQ(cancelled.status(), job_status::cancelled);
    auto owned = std::make_shared<int>(42);
    std::weak_ptr<int> lifetime = owned;
    const auto rejected = system.dispatcher()
                              .try_run("rejected", std::move(owned),
                                       [](job_context&, auto&)
                                       {
                                           FAIL();
                                       })
                              .admission();
    ASSERT_NE(rejected.error_if(), nullptr);
    EXPECT_EQ(rejected.error_if()->code, job_errc::capacity_exceeded);
    EXPECT_TRUE(lifetime.expired());
    system.wait_idle();
    cancelled = {};
    EXPECT_EQ(system.statistics().admission_records, 0U);
    system.shutdown();
    const auto closed = system.dispatcher().try_fence("closed", {}).admission();
    ASSERT_NE(closed.error_if(), nullptr);
    EXPECT_EQ(closed.error_if()->code, job_errc::stopped);
    EXPECT_EQ(system.statistics().admission_records, 0U);
}

/// @brief Invalid or foreign prerequisites never reach the ready queue or retain storage.
TEST(admission_scope_tests, checked_dependencies_reject_invalid_inputs)
{
    job_system system{1};
    job_system other{1};
    const auto dispatcher = system.dispatcher();
    const auto source = other.dispatcher().try_fence("source", {});
    ASSERT_TRUE(source.wait_result().has_value());
    const auto refused = dispatcher.try_after(source, "invalid",
                                              [](job_context&)
                                              {
                                                  FAIL();
                                              });
    const auto invalid = dispatcher.try_fence("invalid", {task_handle{}});
    const auto continuation = refused.admission();
    const auto fence = invalid.admission();
    ASSERT_NE(continuation.error_if(), nullptr);
    ASSERT_NE(fence.error_if(), nullptr);
    EXPECT_EQ(continuation.error_if()->code, job_errc::invalid_handle);
    EXPECT_EQ(fence.error_if()->code, job_errc::invalid_handle);
    EXPECT_EQ(system.statistics().submitted, 0U);
    EXPECT_EQ(system.statistics().admission_records, 0U);
}
} // namespace atlas::jobs::tests
