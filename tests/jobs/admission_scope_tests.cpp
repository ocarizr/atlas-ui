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
    EXPECT_THROW(range.wait(), job_error);
    EXPECT_THROW(std::rethrow_exception(range.exception()), job_capacity_exceeded);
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
    auto root =
        system.dispatcher().run("root", &calls,
                                [](job_context& context, auto& count)
                                {
                                    context.spawn("child", count,
                                                  [](job_context& child, auto& result)
                                                  {
                                                      child.spawn("accepted", result,
                                                                  [](job_context&, auto& value)
                                                                  {
                                                                      ++*value;
                                                                  });
                                                      child.spawn("rejected", result,
                                                                  [](job_context&, auto&)
                                                                  {
                                                                      FAIL();
                                                                  });
                                                  });
                                });
    EXPECT_THROW(root.wait(), job_error);
    EXPECT_THROW(std::rethrow_exception(root.exception()), job_capacity_exceeded);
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
    EXPECT_THROW(system.dispatcher().after(source, "rejected",
                                           [](job_context&)
                                           {
                                           }),
                 job_capacity_exceeded);
    callback.wait();
    EXPECT_EQ(delivered, 1);
    system.wait_idle();
    EXPECT_EQ(system.statistics().admission_records, 3U);
    callback = {};
    auto next = system.dispatcher().after(source, "recovered",
                                          [](job_context&)
                                          {
                                          });
    next.wait();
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
    EXPECT_THROW(cancelled.wait(), job_error);
    EXPECT_EQ(cancelled.status(), job_status::cancelled);
    auto owned = std::make_shared<int>(42);
    std::weak_ptr<int> lifetime = owned;
    EXPECT_THROW(system.dispatcher().run("rejected", std::move(owned),
                                         [](job_context&, auto&)
                                         {
                                             FAIL();
                                         }),
                 job_capacity_exceeded);
    EXPECT_TRUE(lifetime.expired());
    system.wait_idle();
    cancelled = {};
    EXPECT_EQ(system.statistics().admission_records, 0U);
    system.shutdown();
    EXPECT_THROW(system.dispatcher().fence("closed", {}), std::logic_error);
    EXPECT_EQ(system.statistics().admission_records, 0U);
}
} // namespace atlas::jobs::tests
