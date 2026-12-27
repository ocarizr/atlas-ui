/**
 * @file
 * @brief Behavioral coverage for graph validation with isolated scenario ownership and cleanup.
 */

#include "../../libs/jobs/src/preparation_limit.hpp"
#include "job_system_fixture.hpp"

#include <atomic>
#include <string>
#include <vector>

namespace atlas::jobs::tests
{
/// @brief Scenario state for cyclic graph tests, isolated per test and released through RAII.
class cyclic_graph_tests : public testing::TestWithParam<std::size_t>
{
};

/// @brief Verify rejects cycles before any callback is published.
TEST_P(cyclic_graph_tests, rejects_cycles_before_any_callback_is_published)
{
    job_system scheduler{2};
    job_graph graph;
    std::atomic<int> executed{0};
    graph.add("independent root",
              [&]
              {
                  ++executed;
              });
    std::vector<job_id> cycle;
    cycle.reserve(GetParam());
    for (std::size_t index = 0; index < GetParam(); ++index)
    {
        cycle.push_back(graph.add("cycle node",
                                  [&]
                                  {
                                      ++executed;
                                  }));
    }

    for (std::size_t index = 0; index < cycle.size(); ++index)
    {
        EXPECT_TRUE(graph.precedes(cycle[index], cycle[(index + 1) % cycle.size()]).has_value());
    }

    const auto rejected = scheduler.submit_graph(graph);
    const auto checked = rejected.admission();
    ASSERT_NE(checked.error_if(), nullptr);
    EXPECT_EQ(checked.error_if()->code, job_errc::dependency_cycle);
    EXPECT_EQ(checked.error_if()->origin, cycle.front().id());
    const auto replay = scheduler.wait_result(rejected);
    ASSERT_NE(replay.error_if(), nullptr);
    EXPECT_EQ(replay.error_if()->code, job_errc::dependency_cycle);
    EXPECT_FALSE(rejected.status(cycle.front()).has_value());
    EXPECT_TRUE(rejected.failure_name(cycle.front()).empty());

    scheduler.wait_idle();
    EXPECT_EQ(executed.load(), 0);
    EXPECT_EQ(scheduler.statistics().submitted, 0U);
}

INSTANTIATE_TEST_SUITE_P(cycle_lengths, cyclic_graph_tests, testing::Values(1U, 2U, 7U));

/// @brief Reject a later callback's storage before publishing any graph nodes, then retry.
TEST_F(job_system_fixture, callback_storage_failure_cannot_publish_a_partial_graph)
{
    job_graph graph;
    std::atomic<int> executed{0};
    graph.add("first",
              [&]
              {
                  ++executed;
              });
    graph.add("second",
              [&]
              {
                  ++executed;
              });
    {
        const detail::preparation_limit limit{1};
        const auto checked = system.submit_graph(graph).admission();
        ASSERT_NE(checked.error_if(), nullptr);
        EXPECT_EQ(checked.error_if()->code, job_errc::storage_exhausted);
    }
    EXPECT_EQ(system.statistics().submitted, 0U);
    EXPECT_EQ(system.statistics().admission_records, 0U);
    EXPECT_EQ(executed.load(), 0);
    EXPECT_TRUE(system.wait_result(system.submit_graph(graph)).has_value());
    EXPECT_EQ(executed.load(), 2);
}
} // namespace atlas::jobs::tests
