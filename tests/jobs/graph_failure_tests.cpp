/**
 * @file
 * @brief Behavioral coverage for graph failure with isolated scenario ownership and cleanup.
 */

#include "job_system_fixture.hpp"

#include <atomic>
#include <string>

namespace atlas::jobs::tests
{
/// @brief Verify failed prerequisites skip descendants but not independent branches.
TEST_F(job_system_fixture, failed_prerequisites_skip_descendants_but_not_independent_branches)
{
    job_graph graph;
    std::atomic<int> forbidden{0};
    std::atomic<int> independent{0};
    const auto failed =
        graph.add("bad input",
                  []() noexcept
                  {
                      return job_result::failure(job_failure{job_errc::callback_failed, 13});
                  });
    const auto child = graph.add("child",
                                 [&]
                                 {
                                     ++forbidden;
                                 });
    const auto descendant = graph.add("descendant",
                                      [&]
                                      {
                                          ++forbidden;
                                      });
    const auto other = graph.add("independent",
                                 [&]
                                 {
                                     ++independent;
                                 });
    EXPECT_TRUE(graph.precedes(failed, child).has_value());
    EXPECT_TRUE(graph.precedes(child, descendant).has_value());
    const auto execution = system.submit_graph(graph);
    const auto failure = system.wait_result(execution);
    ASSERT_NE(failure.error_if(), nullptr);
    EXPECT_EQ(failure.error_if()->code, job_errc::callback_failed);
    EXPECT_EQ(failure.error_if()->detail, 13U);
    EXPECT_EQ(failure.error_if()->origin, failed.id());

    EXPECT_EQ(forbidden.load(), 0);
    EXPECT_EQ(independent.load(), 1);
    EXPECT_EQ(execution.status(failed), job_status::failed);
    EXPECT_EQ(execution.status(child), job_status::skipped);
    EXPECT_EQ(execution.status(descendant), job_status::skipped);
    EXPECT_EQ(execution.status(other), job_status::succeeded);
    EXPECT_EQ(execution.failure_name(child), "bad input");
    EXPECT_EQ(execution.failure_name(failed), "bad input");
    EXPECT_TRUE(execution.failure_name(other).empty());
    EXPECT_TRUE(execution.failure_name({}).empty());
    const auto inherited = execution.outcome(child);
    ASSERT_NE(inherited.error_if(), nullptr);
    EXPECT_EQ(inherited.error_if()->origin, failed.id());
    EXPECT_EQ(inherited.error_if()->detail, 13U);
    EXPECT_TRUE(execution.outcome(other).has_value());
    EXPECT_TRUE(system
                    .wait_result(system.submit(
                        []
                        {
                        }))
                    .has_value());
}

/// @brief Verify aggregate failure uses insertion order and preserves all causes.
TEST_F(job_system_fixture, aggregate_failure_uses_insertion_order_and_preserves_all_causes)
{
    job_graph graph;
    const auto first =
        graph.add("first",
                  [&]() noexcept
                  {
                      gate.wait();
                      return job_result::failure(job_failure{job_errc::callback_failed, 42});
                  });
    const auto second =
        graph.add("second",
                  []() noexcept
                  {
                      return job_result::failure(job_failure{job_errc::callback_failed, 47});
                  });
    const auto execution = system.submit_graph(graph);
    // Observing the second failure proves it failed before releasing the first.
    std::promise<void> observed;
    auto ready = observed.get_future();
    system.submit(
        [&]
        {
            observed.set_value();
        });
    EXPECT_EQ(ready.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    EXPECT_EQ(execution.status(second), job_status::failed);
    const auto pending = execution.outcome(first);
    EXPECT_TRUE(pending.error_if() && pending.error_if()->code == job_errc::not_ready);
    EXPECT_TRUE(execution.failure_name(first).empty());
    gate.open();
    for (int observation = 0; observation < 2; ++observation)
    {
        const auto result = system.wait_result(execution);
        ASSERT_NE(result.error_if(), nullptr);
        EXPECT_EQ(result.error_if()->origin, first.id());
        EXPECT_EQ(result.error_if()->code, job_errc::callback_failed);
        EXPECT_EQ(result.error_if()->detail, 42U);
        EXPECT_EQ(execution.failure_name(first), "first");
        EXPECT_EQ(execution.failure_name(second), "second");
    }

    const auto other = execution.outcome(second);
    ASSERT_NE(other.error_if(), nullptr);
    EXPECT_EQ(other.error_if()->origin, second.id());
    EXPECT_EQ(other.error_if()->detail, 47U);
}

/// @brief Verify rejects default and foreign job ids without adding edges.
TEST_F(job_system_fixture, rejects_default_and_foreign_job_ids_without_adding_edges)
{
    job_graph graph;
    job_graph other;
    const auto first = graph.add("first",
                                 []
                                 {
                                 });
    const auto foreign = other.add("foreign",
                                   []
                                   {
                                   });
    for (const auto& edge : {std::pair{job_id{}, first}, std::pair{first, job_id{}},
                             std::pair{foreign, first}, std::pair{first, foreign}})
    {
        const auto invalid = graph.precedes(edge.first, edge.second);
        ASSERT_NE(invalid.error_if(), nullptr);
        EXPECT_EQ(invalid.error_if()->code, job_errc::invalid_handle);
    }

    const auto execution = system.submit_graph(graph);
    EXPECT_TRUE(system.wait_result(execution).has_value());
    EXPECT_FALSE(execution.status({}).has_value());
    EXPECT_TRUE(execution.failure_name(foreign).empty());
    const auto invalid = execution.outcome(foreign);
    ASSERT_NE(invalid.error_if(), nullptr);
    EXPECT_EQ(invalid.error_if()->code, job_errc::invalid_handle);
    EXPECT_TRUE(execution.outcome(first).has_value());
}

/// @brief Verify rejects invalid graph waits and worker side graph waits.
TEST_F(job_system_fixture, rejects_invalid_graph_waits_and_worker_side_graph_waits)
{
    const auto missing = system.wait_result(graph_handle{});
    ASSERT_NE(missing.error_if(), nullptr);
    EXPECT_EQ(missing.error_if()->code, job_errc::invalid_handle);
    job_graph graph;
    const auto execution = system.submit_graph(graph);
    job_system other{1};
    const auto invalid = other.wait_result(execution);
    ASSERT_NE(invalid.error_if(), nullptr);
    EXPECT_EQ(invalid.error_if()->code, job_errc::invalid_handle);
    EXPECT_TRUE(system.wait_result(execution).has_value());
    ASSERT_TRUE(system
                    .wait_result(system.submit(
                        [&]
                        {
                            const auto worker = system.wait_result(execution);
                            ASSERT_NE(worker.error_if(), nullptr);
                            EXPECT_EQ(worker.error_if()->code, job_errc::wrong_thread);
                        }))
                    .has_value());
    EXPECT_FALSE(graph_handle{}.status({}).has_value());
}

/// @brief Verify rejects empty names and callbacks.
TEST(graph_builder_tests, rejects_empty_names_and_callbacks)
{
    job_graph graph;
    const auto unnamed = graph
                             .add("",
                                  []
                                  {
                                  })
                             .validation();
    ASSERT_NE(unnamed.error_if(), nullptr);
    EXPECT_EQ(unnamed.error_if()->code, job_errc::invalid_name);
    const auto empty = graph.add("empty callback", {}).validation();
    ASSERT_NE(empty.error_if(), nullptr);
    EXPECT_EQ(empty.error_if()->code, job_errc::invalid_callback);
    EXPECT_EQ(graph
                  .add("first valid",
                       []
                       {
                       })
                  .id(),
              1U);
}

/// @brief Scenario state for skipped chain tests, isolated per test and released through RAII.
class skipped_chain_tests : public testing::TestWithParam<std::size_t>
{
};

/// @brief Verify deep failure propagation finishes without running descendants.
TEST_P(skipped_chain_tests, deep_failure_propagation_finishes_without_running_descendants)
{
    job_system scheduler{2};
    job_graph graph;
    std::atomic<int> forbidden{0};
    auto previous =
        graph.add("failed root",
                  []() noexcept
                  {
                      return job_result::failure(job_failure{job_errc::callback_failed, 1});
                  });
    for (std::size_t index = 0; index < GetParam(); ++index)
    {
        const auto next = graph.add("descendant",
                                    [&]
                                    {
                                        ++forbidden;
                                    });
        EXPECT_TRUE(graph.precedes(previous, next).has_value());
        previous = next;
    }

    const auto execution = scheduler.submit_graph(graph);
    EXPECT_FALSE(scheduler.wait_result(execution).has_value());
    EXPECT_EQ(execution.failure_name(previous), "failed root");
    EXPECT_EQ(execution.status(previous), job_status::skipped);
    EXPECT_EQ(forbidden.load(), 0);
    const auto counts = scheduler.statistics();
    EXPECT_EQ(counts.failed, 1U);
    EXPECT_EQ(counts.skipped, GetParam());
    EXPECT_EQ(counts.completed, GetParam() + 1);
}

INSTANTIATE_TEST_SUITE_P(depths, skipped_chain_tests, testing::Values(1U, 128U, 4096U));
} // namespace atlas::jobs::tests
