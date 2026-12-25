/**
 * @file
 * @brief Behavioral coverage for failure with isolated scenario ownership and cleanup.
 */

#include "job_system_fixture.hpp"

#include <atomic>

namespace atlas::jobs::tests
{
/// @brief Refused configurations own no worker, queue entry or admission lease.
class job_system_construction_tests : public testing::TestWithParam<job_errc>
{
};

/// @brief A rejected scheduler cannot admit work through any producer.
TEST_P(job_system_construction_tests, invalid_configuration_keeps_all_producers_closed)
{
    const auto code = GetParam();
    job_system_options options;
    options.max_admission_records = 1;
    if (code == job_errc::invalid_worker_count)
    {
        options.worker_count = 0;
    }
    else if (code == job_errc::invalid_sanitizer)
    {
        options.sanitizer.cache_line_size = 0;
    }
    else
    {
        options.scratch.upstream = nullptr;
    }

    job_system pool{options};
    const auto refused = [code](job_result result)
    {
        ASSERT_NE(result.error_if(), nullptr);
        EXPECT_EQ(result.error_if()->code, code);
    };
    refused(pool.initialization());
    const auto client = pool.dispatcher();
    auto direct = client.try_run("direct",
                                 [](job_context&)
                                 {
                                     FAIL();
                                 });
    refused(direct.admission());
    refused(direct.wait_result());
    refused(client.try_fence("fence", {}).admission());
    refused(client.callbacks()
                .on_complete(direct, "notice",
                             [](job_context&, const task_handle&)
                             {
                                 FAIL();
                             })
                .admission());
    const auto independent = pool.submit(
        []
        {
            FAIL();
        });
    refused(independent.admission());
    refused(pool.wait_result(independent));
    job_graph graph;
    graph.add("graph",
              []
              {
                  FAIL();
              });
    const auto execution = pool.submit_graph(graph);
    refused(execution.admission());
    refused(pool.wait_result(execution));
    EXPECT_EQ(pool.dispatch_callbacks(), 0U);
    refused(pool.try_wait_idle());
    refused(pool.try_shutdown());
    EXPECT_EQ(pool.statistics().workers, 0U);
    EXPECT_EQ(pool.statistics().submitted, 0U);
    EXPECT_EQ(pool.statistics().admission_peak, 0U);
}

INSTANTIATE_TEST_SUITE_P(configuration, job_system_construction_tests,
                         testing::Values(job_errc::invalid_worker_count,
                                         job_errc::invalid_sanitizer, job_errc::invalid_scratch));

/// @brief Verify rejects empty jobs without changing counters.
TEST_F(job_system_fixture, rejects_empty_jobs_without_changing_counters)
{
    ASSERT_TRUE(system.initialization().has_value());
    const auto rejected = system.submit({});
    const auto checked = rejected.admission();
    ASSERT_NE(checked.error_if(), nullptr);
    EXPECT_EQ(checked.error_if()->code, job_errc::invalid_callback);
    const auto waited = system.wait_result(rejected);
    ASSERT_NE(waited.error_if(), nullptr);
    EXPECT_EQ(waited.error_if()->code, job_errc::invalid_callback);
    EXPECT_EQ(system.statistics().submitted, 0U);
}

/// @brief Verify propagates failures without losing the worker.
TEST_F(job_system_fixture, propagates_failures_without_losing_the_worker)
{
    const auto failed = system.submit(
        []() noexcept
        {
            return job_result::failure(job_failure{job_errc::callback_failed, 31});
        });
    const auto observed = system.wait_result(failed);
    ASSERT_NE(observed.error_if(), nullptr);
    EXPECT_EQ(observed.error_if()->code, job_errc::callback_failed);
    EXPECT_EQ(observed.error_if()->detail, 31U);
    std::atomic<bool> executed{false};
    ASSERT_TRUE(system
                    .wait_result(system.submit(
                        [&]
                        {
                            executed = true;
                        }))
                    .has_value());
    EXPECT_TRUE(executed.load());
}

/// @brief Verify rejects invalid and foreign handles.
TEST_F(job_system_fixture, rejects_invalid_and_foreign_handles)
{
    const auto empty = system.wait_result(job_handle{});
    ASSERT_NE(empty.error_if(), nullptr);
    EXPECT_EQ(empty.error_if()->code, job_errc::invalid_handle);
    job_system other{1};
    const auto foreign = other.submit(
        []
        {
        });
    const auto wrong = system.wait_result(foreign);
    ASSERT_NE(wrong.error_if(), nullptr);
    EXPECT_EQ(wrong.error_if()->code, job_errc::invalid_handle);
}

/// @brief Worker refusal leaves the pool open for the coordinator to drain.
TEST_F(job_system_fixture, workers_cannot_drain_or_stop_the_runtime)
{
    const auto job = system.submit(
        [&]
        {
            const auto idle = system.try_wait_idle();
            const auto stop = system.try_shutdown();
            ASSERT_NE(idle.error_if(), nullptr);
            ASSERT_NE(stop.error_if(), nullptr);
            EXPECT_EQ(idle.error_if()->code, job_errc::wrong_thread);
            EXPECT_EQ(stop.error_if()->code, job_errc::wrong_thread);
        });
    ASSERT_TRUE(system.wait_result(job).has_value());
    EXPECT_TRUE(system.try_wait_idle().has_value());
    EXPECT_TRUE(system
                    .submit(
                        []
                        {
                        })
                    .admission()
                    .has_value());
    EXPECT_TRUE(system.try_shutdown().has_value());
    EXPECT_TRUE(system.try_shutdown().has_value());
}

/// @brief Retained results cannot mask permanent closure as temporary capacity pressure.
TEST(job_system_lifecycle_tests, shutdown_precedes_capacity_for_checked_root_admission)
{
    job_system_options options;
    options.max_admission_records = 1;
    job_system pool{options};
    const auto jobs = pool.dispatcher();
    const auto retained = jobs.try_run("retained",
                                       [](job_context&)
                                       {
                                       });
    ASSERT_TRUE(retained.admission().has_value());
    ASSERT_TRUE(pool.try_shutdown().has_value());
    const auto rejected = jobs.try_run("closed",
                                       [](job_context&)
                                       {
                                           ADD_FAILURE();
                                       })
                              .admission();
    ASSERT_NE(rejected.error_if(), nullptr);
    EXPECT_EQ(rejected.error_if()->code, job_errc::stopped);
    EXPECT_EQ(pool.statistics().submitted, 1U);
}

/// @brief Verify rejects worker side handle wait even when the job already completed.
TEST_F(job_system_fixture, rejects_worker_side_handle_wait_even_when_the_job_already_completed)
{
    const auto completed = system.submit(
        []
        {
        });
    ASSERT_TRUE(system.wait_result(completed).has_value());
    std::atomic<bool> rejected{false};
    ASSERT_TRUE(system
                    .wait_result(system.submit(
                        [&]
                        {
                            const auto blocked = system.wait_result(completed);
                            rejected = blocked.error_if() &&
                                       blocked.error_if()->code == job_errc::wrong_thread;
                        }))
                    .has_value());
    EXPECT_TRUE(rejected.load());
}
} // namespace atlas::jobs::tests
