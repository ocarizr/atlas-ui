/**
 * @file
 * @brief Behavioral coverage for trace with isolated scenario ownership and cleanup.
 */

#include "job_system_fixture.hpp"

#include <algorithm>

namespace atlas::jobs::tests
{
/// @brief New capture fields must not shift existing positional record initializers.
TEST(trace_tests, preserves_existing_record_aggregate_prefix)
{
    using ns = std::chrono::nanoseconds; ///< Public record timestamps use nanosecond offsets.
    const task_trace record{1,     0,     1,     job_priority::normal,  "name", "category", {},
                            0,     false, false, job_status::succeeded, ns{1},  ns{2},      ns{3},
                            ns{4}, {}};
    EXPECT_EQ(record.submitted, ns{1});
    EXPECT_EQ(record.started, ns{2});
    EXPECT_EQ(record.body_finished, ns{3});
    EXPECT_EQ(record.completed, ns{4});
    EXPECT_EQ(record.queued, ns{});
}

/// @brief Verify cancelled dispatch records priority and suppressed execution.
TEST(trace_tests, cancelled_dispatch_records_priority_and_suppressed_execution)
{
    job_system_options options;
    options.trace_capacity = 2;
    job_system system{options};
    std::stop_source stop;
    stop.request_stop();
    auto cancelled = system.dispatcher()
                         .with_options({job_priority::background, stop.get_token()})
                         .run("cancelled",
                              [](job_context&)
                              {
                                  FAIL();
                              });
    auto skipped = system.dispatcher().after(cancelled, "skipped",
                                             [](job_context&)
                                             {
                                                 FAIL();
                                             });
    EXPECT_FALSE(skipped.wait_result().has_value());
    const auto report = system.trace_report();
    ASSERT_EQ(report.tasks.size(), 2U);
    EXPECT_EQ(report.pending, 0U);
    EXPECT_EQ(report.tasks[0].status, job_status::cancelled);
    EXPECT_EQ(report.tasks[0].priority, job_priority::background);
    EXPECT_EQ(report.tasks[1].status, job_status::skipped);
    EXPECT_LT(report.tasks[0].dispatch_index, report.tasks[1].dispatch_index);
    if (const auto observed = cancelled.timing())
    {
        EXPECT_EQ(observed->execution.count(), 0);
    }
    else
    {
        ADD_FAILURE() << "Completed task has no timing";
    }
}

/// @brief Verify disabled tracing retains no task records.
TEST(trace_tests, disabled_tracing_retains_no_task_records)
{
    job_system system{1};
    EXPECT_TRUE(system.dispatcher()
                    .run("plain",
                         [](job_context&)
                         {
                         })
                    .wait_result()
                    .has_value());
    const auto report = system.trace_report();
    EXPECT_FALSE(report.enabled);
    EXPECT_TRUE(report.tasks.empty());
}

/// @brief Verify bounded tracing records identity categories dependencies and child joins.
TEST(trace_tests, bounded_tracing_records_identity_categories_dependencies_and_child_joins)
{
    job_system_options options;
    options.worker_count = 2;
    options.trace_capacity = 3;
    job_system system{options};
    auto root = system.dispatcher().run(job_label{"root", "phase-a"},
                                        [](job_context& context)
                                        {
                                            context.spawn("child",
                                                          [](job_context&)
                                                          {
                                                          });
                                        });
    auto next = system.dispatcher().after(root, job_label{"next", "phase-b"},
                                          [](job_context&)
                                          {
                                          });
    EXPECT_TRUE(next.wait_result().has_value());
    EXPECT_TRUE(system.dispatcher()
                    .run("overflow",
                         [](job_context&)
                         {
                         })
                    .wait_result()
                    .has_value());
    const auto report = system.trace_report();
    ASSERT_EQ(report.tasks.size(), 3U);
    EXPECT_EQ(report.dropped, 1U);
    EXPECT_EQ(report.pending, 0U);
    const auto child = std::ranges::find(report.tasks, std::string{"child"}, &task_trace::name);
    ASSERT_NE(child, report.tasks.end());
    EXPECT_EQ(child->parent_id, root.id());
    EXPECT_EQ(child->category, "phase-a");
    const auto successor = std::ranges::find(report.tasks, next.id(), &task_trace::id);
    ASSERT_NE(successor, report.tasks.end());
    EXPECT_EQ(successor->prerequisites, std::vector<std::uint64_t>{root.id()});
    EXPECT_EQ(next.category(), "phase-b");
    for (const auto& task : report.tasks)
    {
        EXPECT_LT(task.worker_index, options.worker_count);
        EXPECT_LE(task.submitted, task.started);
        EXPECT_LE(task.started, task.body_finished);
        EXPECT_LE(task.body_finished, task.completed);
    }
}

/// @brief Verify trace snapshots expose pending records and failed successor outcomes.
TEST_F(job_system_fixture, trace_snapshots_expose_pending_records_and_failed_successor_outcomes)
{
    job_system_options options;
    options.worker_count = 2;
    options.trace_capacity = 2;
    job_system traced{options};

    /// @brief Scenario state for release on exit, isolated per test and released through RAII.
    struct release_on_exit
    {
        /// @brief Scenario-owned gate used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        signal_gate& gate;

        /// @brief Release release on exit resources and complete its scoped cleanup.
        ~release_on_exit() noexcept
        {
            gate.open();
        }
    } release{gate};

    auto held = traced.dispatcher().run("held", &gate,
                                        [](job_context&, signal_gate*& waiting) noexcept
                                        {
                                            waiting->wait();
                                            return job_result::failure(
                                                job_failure{job_errc::callback_failed, 1});
                                        });
    auto skipped = traced.dispatcher().after(held, "skipped",
                                             [](job_context&)
                                             {
                                                 FAIL();
                                             });
    const auto live = traced.trace_report();
    EXPECT_EQ(live.pending, 2U);
    EXPECT_TRUE(live.tasks.empty());
    gate.open();
    EXPECT_FALSE(skipped.wait_result().has_value());
    const auto complete = traced.trace_report();
    EXPECT_EQ(complete.pending, 0U);
    ASSERT_EQ(complete.tasks.size(), 2U);
    EXPECT_EQ(complete.tasks[0].status, job_status::failed);
    EXPECT_EQ(complete.tasks[1].status, job_status::skipped);
}
} // namespace atlas::jobs::tests
