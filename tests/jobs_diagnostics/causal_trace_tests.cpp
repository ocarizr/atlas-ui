/** @file @brief Causal export preserves dependency, join, identity and incomplete-capture evidence.
 */
#include <atlas/jobs/job_system.hpp>
#include <atlas/jobs_diagnostics/causal_trace.hpp>
#include <gtest/gtest.h>
#include <sstream>

namespace atlas::jobs_diagnostics::tests
{
/// @brief Large steady-clock offsets must retain the integer nanosecond fraction in JSON.
TEST(causal_trace_tests, preserves_nanoseconds_in_long_runtime_offsets)
{
    jobs::job_trace_report report{true, 1, 0, 0, {}};
    report.runtime_id = 1;
    jobs::task_trace task;
    task.id = 1;
    task.name = "long-lived";
    task.status = jobs::job_status::succeeded;
    task.submitted = task.queued = task.started = task.body_finished = task.completed =
        std::chrono::nanoseconds{90071992547410123};
    report.tasks.push_back(task);
    const std::array captures{causal_capture{report, 1}};
    std::ostringstream output;
    EXPECT_EQ(write_causal_trace(output, captures), trace_status::success);
    EXPECT_NE(output.str().find("\"ts\":90071992547410.123"), std::string::npos);
}

/// @brief Dependency and implicit descendant joins remain visible on one combined timeline.
TEST(causal_trace_tests, exports_chain_fan_in_and_parent_join)
{
    jobs::job_system_options options;
    options.worker_count = 2;
    options.trace_capacity = 5;
    jobs::job_system pool{options};
    const auto first = pool.dispatcher().run("quote\"root",
                                             [](jobs::job_context& context)
                                             {
                                                 context.spawn("child",
                                                               [](jobs::job_context&)
                                                               {
                                                               });
                                             });
    const auto second = pool.dispatcher().run("independent",
                                              [](jobs::job_context&)
                                              {
                                              });
    const std::array prerequisites{first, second};
    ASSERT_TRUE(pool.dispatcher().fence("fan-in", prerequisites).wait_result().has_value());
    pool.shutdown();
    const auto report = pool.trace_report();
    const std::array captures{causal_capture{report, 17}};
    std::ostringstream trace;
    EXPECT_EQ(write_causal_trace(trace, captures), trace_status::success);
    const auto result = trace.str();
    EXPECT_NE(result.find("quote\\\"root"), std::string::npos);
    EXPECT_NE(result.find("jobs.dependency"), std::string::npos);
    EXPECT_NE(result.find("jobs.spawn"), std::string::npos);
    EXPECT_NE(result.find("jobs.join"), std::string::npos);
    EXPECT_NE(result.find("\"ph\":\"s\""), std::string::npos);
    EXPECT_NE(result.find("\"ph\":\"f\""), std::string::npos);
    EXPECT_NE(result.find("\"batch_id\":17"), std::string::npos);
    EXPECT_NE(result.find("\"missing_edges\":0"), std::string::npos);
}

/// @brief Independent runtime-local task IDs must never alias in combined captures.
TEST(causal_trace_tests, separates_runtimes_and_rejects_duplicate_snapshots)
{
    jobs::job_system_options options;
    options.trace_capacity = 1;
    jobs::job_system first{options};
    jobs::job_system second{options};
    ASSERT_TRUE(first.dispatcher().fence("first", {}).wait_result().has_value());
    ASSERT_TRUE(second.dispatcher().fence("second", {}).wait_result().has_value());
    const auto one = first.trace_report();
    const auto two = second.trace_report();
    const std::array combined{causal_capture{one, 2}, causal_capture{two, 2}};
    std::ostringstream trace;
    EXPECT_EQ(write_causal_trace(trace, combined), trace_status::success);
    EXPECT_NE(trace.str().find("\"runtime_id\":" + std::to_string(one.runtime_id)),
              std::string::npos);
    EXPECT_NE(trace.str().find("\"runtime_id\":" + std::to_string(two.runtime_id)),
              std::string::npos);
    const std::array duplicates{causal_capture{one, 2}, causal_capture{one, 3}};
    std::ostringstream rejected;
    EXPECT_EQ(write_causal_trace(rejected, duplicates), trace_status::invalid_runtime);
    EXPECT_TRUE(rejected.str().empty());
}

/// @brief Saturation is data in the exported document; a partial graph is never called complete.
TEST(causal_trace_tests, exports_loss_and_pending_without_inventing_missing_endpoints)
{
    jobs::job_system_options options;
    options.trace_capacity = 1;
    jobs::job_system pool{options};
    ASSERT_TRUE(pool.dispatcher().fence("admitted", {}).wait_result().has_value());
    ASSERT_TRUE(pool.dispatcher().fence("dropped", {}).wait_result().has_value());
    const auto report = pool.trace_report();
    std::ostringstream trace;
    const std::array captures{causal_capture{report, 0}};
    EXPECT_EQ(write_causal_trace(trace, captures), trace_status::success);
    EXPECT_NE(trace.str().find("\"dropped\":1"), std::string::npos);
    EXPECT_NE(trace.str().find("\"pending\":0"), std::string::npos);
    EXPECT_EQ(trace.str().find("\"name\":\"dropped\""), std::string::npos);
}
} // namespace atlas::jobs_diagnostics::tests
