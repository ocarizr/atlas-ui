/**
 * @file
 * @brief Behavioral coverage for graph execution with isolated scenario ownership and cleanup.
 */

#include "job_system_fixture.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <vector>

namespace atlas::jobs::tests
{
/// @brief Verify graph chain observes prerequisite writes.
TEST_F(job_system_fixture, graph_chain_observes_prerequisite_writes)
{
    job_graph graph;
    int value = 0;
    const auto first = graph.add("produce",
                                 [&]
                                 {
                                     value = 21;
                                 });
    const auto second = graph.add("transform",
                                  [&]
                                  {
                                      value *= 2;
                                  });
    const auto third = graph.add("consume",
                                 [&]
                                 {
                                     EXPECT_EQ(value, 42);
                                 });
    EXPECT_TRUE(graph.precedes(first, second).has_value());
    EXPECT_TRUE(graph.precedes(second, third).has_value());
    const auto execution = system.submit_graph(graph);
    EXPECT_TRUE(system.wait_result(execution).has_value());
    EXPECT_EQ(execution.status(third), job_status::succeeded);
    EXPECT_TRUE(system.wait_result(execution).has_value());
}

/// @brief Scenario state for graph width tests, isolated per test and released through RAII.
class graph_width_tests : public testing::TestWithParam<std::size_t>
{
};

/// @brief Verify fan out and fan in execute each callback once.
TEST_P(graph_width_tests, fan_out_and_fan_in_execute_each_callback_once)
{
    job_system scheduler{GetParam()};
    job_graph graph;
    std::array<int, 64> values{};
    const auto root = graph.add("root",
                                [&]
                                {
                                    values.fill(1);
                                });
    const auto join = graph.add("join",
                                [&]
                                {
                                    for (const auto value : values)
                                    {
                                        EXPECT_EQ(value, 2);
                                    }
                                });
    for (std::size_t index = 0; index < values.size(); ++index)
    {
        const auto branch = graph.add("branch",
                                      [&, index]
                                      {
                                          ++values[index];
                                      });
        EXPECT_TRUE(graph.precedes(root, branch).has_value());
        EXPECT_TRUE(graph.precedes(branch, join).has_value());
    }

    EXPECT_TRUE(scheduler.wait_result(scheduler.submit_graph(graph)).has_value());
    EXPECT_EQ(scheduler.statistics().completed, 66U);
}

INSTANTIATE_TEST_SUITE_P(worker_counts, graph_width_tests, testing::Values(1U, 2U, 4U));

/// @brief Verify a pending dependency does not occupy the other worker.
TEST_F(job_system_fixture, a_pending_dependency_does_not_occupy_the_other_worker)
{
    job_graph graph;
    std::promise<void> started;
    auto observed = started.get_future();
    const auto root = graph.add("held root",
                                [&]
                                {
                                    gate.wait();
                                });
    const auto dependent = graph.add("dependent",
                                     []
                                     {
                                     });
    EXPECT_TRUE(graph.precedes(root, dependent).has_value());
    const auto execution = system.submit_graph(graph);
    system.submit(
        [&]
        {
            started.set_value();
        });
    EXPECT_EQ(observed.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    EXPECT_EQ(execution.status(dependent), job_status::pending);
    gate.open();
    EXPECT_TRUE(system.wait_result(execution).has_value());
}

/// @brief Verify empty graph completes without changing job counts.
TEST_F(job_system_fixture, empty_graph_completes_without_changing_job_counts)
{
    job_graph graph;
    EXPECT_TRUE(system.wait_result(system.submit_graph(graph)).has_value());
    EXPECT_EQ(system.statistics().submitted, 0U);
}

/// @brief Verify duplicate edges do not duplicate execution or dependency counts.
TEST_F(job_system_fixture, duplicate_edges_do_not_duplicate_execution_or_dependency_counts)
{
    job_graph graph;
    std::atomic<int> count{0};
    const auto root = graph.add("root",
                                []
                                {
                                });
    const auto leaf = graph.add("leaf",
                                [&]
                                {
                                    ++count;
                                });
    EXPECT_TRUE(graph.precedes(root, leaf).has_value());
    EXPECT_TRUE(graph.precedes(root, leaf).has_value());
    EXPECT_TRUE(system.wait_result(system.submit_graph(graph)).has_value());
    EXPECT_EQ(count.load(), 1);
}

/// @brief Verify diagnostics distinguish ready running and dependency waiting jobs.
TEST_F(job_system_fixture, diagnostics_distinguish_ready_running_and_dependency_waiting_jobs)
{
    job_graph graph;
    std::promise<void> first_started;
    std::promise<void> second_started;
    auto first = first_started.get_future();
    auto second = second_started.get_future();
    const auto held = graph.add("held",
                                [&]
                                {
                                    first_started.set_value();
                                    gate.wait();
                                });
    graph.add("also held",
              [&]
              {
                  second_started.set_value();
                  gate.wait();
              });
    const auto ready = graph.add("ready",
                                 []
                                 {
                                 });
    const auto pending = graph.add("pending",
                                   []
                                   {
                                   });
    EXPECT_TRUE(graph.precedes(held, pending).has_value());
    const auto execution = system.submit_graph(graph);
    EXPECT_EQ(first.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    EXPECT_EQ(second.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    EXPECT_EQ(execution.status(held), job_status::running);
    EXPECT_EQ(execution.status(ready), job_status::ready);
    EXPECT_EQ(execution.status(pending), job_status::pending);
    const auto counts = system.statistics();
    EXPECT_EQ(counts.running, 2U);
    EXPECT_EQ(counts.queued, 1U);
    EXPECT_EQ(counts.waiting, 1U);
    EXPECT_EQ(counts.submitted, counts.queued + counts.running + counts.waiting + counts.completed);
    gate.open();
    EXPECT_TRUE(system.wait_result(execution).has_value());
}
} // namespace atlas::jobs::tests
