/** @file @brief Opt-in scheduler cost attribution without changing task timing contracts. */
#include <atlas/jobs/completion_callbacks.hpp>
#include <atlas/jobs/job_system.hpp>
#include <gtest/gtest.h>

#include <atomic>
#include <numeric>

namespace atlas::jobs::tests
{
/// @brief Measured locking must preserve caller affinity, child joins, cancellation and failures.
TEST(profile_tests, instrumentation_preserves_callback_and_failure_lifecycle)
{
    job_system_options options;
    options.worker_count = 2;
    options.profile_scheduler = true;
    job_system pool{options};
    std::atomic<unsigned> child_calls{0};
    const auto source = pool.dispatcher().fence("source", {});
    const auto delivered = pool.dispatcher().callbacks().on_complete(
        source, "delivery", &child_calls,
        [](job_context& context, const task_handle&, std::atomic<unsigned>*& calls)
        {
            context.spawn("child", calls,
                          [](job_context&, std::atomic<unsigned>*& count)
                          {
                              ++*count;
                          });
        });
    EXPECT_TRUE(delivered.wait_result().has_value());
    std::stop_source stop;
    stop.request_stop();
    const auto cancelled = pool.dispatcher()
                               .with_options({job_priority::high, stop.get_token()})
                               .run("cancelled",
                                    [](job_context&)
                                    {
                                        FAIL();
                                    });
    EXPECT_FALSE(cancelled.wait_result().has_value());
    const auto failed = pool.dispatcher().run("failed",
                                              [](job_context&) noexcept
                                              {
                                                  return job_result::failure(
                                                      job_failure{job_errc::callback_failed, 1});
                                              });
    EXPECT_FALSE(failed.wait_result().has_value());
    pool.shutdown();
    EXPECT_EQ(child_calls.load(), 1U);
    EXPECT_EQ(cancelled.status(), job_status::cancelled);
    if (const auto observed = cancelled.timing())
    {
        EXPECT_EQ(observed->execution.count(), 0);
    }
    else
    {
        ADD_FAILURE() << "Completed task has no timing";
    }

    EXPECT_EQ(failed.status(), job_status::failed);
    const auto report = pool.profile_report();
    EXPECT_GT(report.storage_bytes, 0U);
    EXPECT_EQ(report.notify_all, 0U);
}

/// @brief Disabled diagnostics retain no histogram samples while public timing stays available.
TEST(profile_tests, disabled_profile_preserves_terminal_timing)
{
    job_system pool{1};
    const auto task = pool.dispatcher().run("plain",
                                            [](job_context&)
                                            {
                                            });
    EXPECT_TRUE(task.wait_result().has_value());
    pool.wait_idle();
    const auto report = pool.profile_report();
    EXPECT_FALSE(report.enabled);
    for (const auto& metric : report.metrics)
    {
        EXPECT_EQ(metric.count, 0U);
    }

    if (const auto observed = task.timing())
    {
        EXPECT_GE(observed->total, observed->execution);
    }
    else
    {
        ADD_FAILURE() << "Completed task has no timing";
    }
}

/// @brief Native captures distinguish runtimes even when their task IDs restart at one.
TEST(profile_tests, trace_identity_survives_runtime_teardown)
{
    job_system_options options;
    options.trace_capacity = 1;
    const auto capture = [&]
    {
        job_system pool{options};
        EXPECT_TRUE(pool.dispatcher()
                        .run("root",
                             [](job_context&)
                             {
                             })
                        .wait_result()
                        .has_value());
        return pool.trace_report();
    };
    const auto first = capture();
    const auto second = capture();
    EXPECT_NE(first.runtime_id, 0U);
    EXPECT_NE(first.runtime_id, second.runtime_id);
    EXPECT_LE(first.epoch, second.epoch);
    ASSERT_EQ(first.tasks.size(), 1U);
    EXPECT_LE(first.tasks.front().submitted, first.tasks.front().queued);
    EXPECT_LE(first.tasks.front().queued, first.tasks.front().started);
}

/// @brief Histograms account for every observed operation and retain bounded storage.
TEST(profile_tests, enabled_profile_attributes_submission_dispatch_and_completion)
{
    job_system_options options;
    options.profile_scheduler = true;
    options.worker_count = 2;
    job_system pool{options};
    const auto first = pool.dispatcher().run("root",
                                             [](job_context& context)
                                             {
                                                 context.spawn("child",
                                                               [](job_context&)
                                                               {
                                                               });
                                             });
    EXPECT_TRUE(pool.dispatcher()
                    .after(first, "dependent",
                           [](job_context&)
                           {
                           })
                    .wait_result()
                    .has_value());
    pool.shutdown();
    const auto report = pool.profile_report();
    ASSERT_TRUE(report.enabled);
    for (const auto& metric : report.metrics)
    {
        EXPECT_EQ(std::accumulate(metric.buckets.begin(), metric.buckets.end(), std::uint64_t{}),
                  metric.count);
        EXPECT_LE(metric.maximum_ns, metric.total_ns);
    }

    const auto measured = [&](scheduler_metric metric) -> const duration_distribution&
    {
        return report.metrics[static_cast<std::size_t>(metric)];
    };
    EXPECT_EQ(measured(scheduler_metric::task_preparation).count, 3U);
    EXPECT_EQ(measured(scheduler_metric::prerequisite_preparation).count, 3U);
    EXPECT_EQ(measured(scheduler_metric::ready_publication).count, 3U);
    EXPECT_EQ(measured(scheduler_metric::queue_selection).count, 3U);
    EXPECT_EQ(measured(scheduler_metric::completion).count, 3U);
    EXPECT_EQ(measured(scheduler_metric::parent_join).count, 1U);
    EXPECT_GT(measured(scheduler_metric::lock_wait).count, 0U);
    EXPECT_EQ(report.notify_all, 0U);
}
} // namespace atlas::jobs::tests
