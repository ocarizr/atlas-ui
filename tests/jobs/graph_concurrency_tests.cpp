/**
 * @file
 * @brief Behavioral coverage for graph concurrency with isolated scenario ownership and cleanup.
 */

#include "job_system_fixture.hpp"

#include <atomic>
#include <cstdint>
#include <ostream>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace atlas::jobs::tests
{
/// @brief Scenario state for graph case, isolated per test and released through RAII.
struct graph_case
{
    /// @brief Scenario-owned workers used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    std::size_t workers;
    /// @brief Scenario-owned seed used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    unsigned seed;
};

/// @brief Print a readable parameter-case description for GoogleTest failure diagnostics.
std::ostream& operator<<(std::ostream& output, const graph_case& parameters)
{
    return output << "workers=" << parameters.workers << ", seed=" << parameters.seed;
}

/// @brief Scenario state for generated graph tests, isolated per test and released through RAII.
class generated_graph_tests : public testing::TestWithParam<graph_case>
{
};

/// @brief Verify dependency results match a sequential reference.
TEST_P(generated_graph_tests, dependency_results_match_a_sequential_reference)
{
    const auto parameters = GetParam();
    std::mt19937 random{parameters.seed};
    job_system scheduler{parameters.workers};
    job_graph graph;
    std::vector<std::uint64_t> results(128);
    std::vector<std::uint64_t> reference(128);
    std::vector<job_id> ids;
    ids.reserve(results.size());
    for (std::size_t index = 0; index < results.size(); ++index)
    {
        std::vector<std::size_t> dependencies;
        reference[index] = 1;
        for (std::size_t previous = 0; previous < index; ++previous)
        {
            if (random() % 7 == 0)
            {
                dependencies.push_back(previous);
                reference[index] += reference[previous];
            }
        }

        ids.push_back(graph.add(std::to_string(index),
                                [&, index, dependencies]
                                {
                                    std::uint64_t value = 1;
                                    for (const auto previous : dependencies)
                                    {
                                        value += results[previous];
                                    }

                                    results[index] = value;
                                }));
        for (const auto dependency : dependencies)
        {
            EXPECT_TRUE(graph.precedes(ids[dependency], ids.back()).has_value());
        }
    }

    const auto execution = scheduler.submit_graph(graph);
    EXPECT_TRUE(scheduler.wait_result(execution).has_value());
    EXPECT_EQ(results, reference);
    for (const auto& id : ids)
    {
        EXPECT_EQ(execution.status(id), job_status::succeeded);
    }
}

INSTANTIATE_TEST_SUITE_P(reproducible_schedules, generated_graph_tests,
                         testing::Values(graph_case{1, 7}, graph_case{2, 7}, graph_case{4, 7},
                                         graph_case{1, 42}, graph_case{2, 42}, graph_case{4, 42},
                                         graph_case{4, 2026}),
                         [](const testing::TestParamInfo<graph_case>& info)
                         {
                             return "workers_" + std::to_string(info.param.workers) + "_seed_" +
                                    std::to_string(info.param.seed);
                         });

/// @brief Verify concurrent graph producers share the pool with independent jobs.
TEST_F(job_system_fixture, concurrent_graph_producers_share_the_pool_with_independent_jobs)
{
    std::atomic<int> executed{0};
    {
        std::vector<std::jthread> producers;
        producers.reserve(4);
        for (int producer = 0; producer < 4; ++producer)
        {
            producers.emplace_back(
                [&]
                {
                    for (int iteration = 0; iteration < 20; ++iteration)
                    {
                        job_graph graph;
                        const auto root = graph.add("root",
                                                    [&]
                                                    {
                                                        ++executed;
                                                    });
                        const auto leaf = graph.add("leaf",
                                                    [&]
                                                    {
                                                        ++executed;
                                                    });
                        EXPECT_TRUE(graph.precedes(root, leaf).has_value());
                        EXPECT_TRUE(system.submit_graph(graph).admission().has_value());
                        system.submit(
                            [&]
                            {
                                ++executed;
                            });
                    }
                });
        }
    }
    system.wait_idle();
    EXPECT_EQ(executed.load(), 240);
    const auto counts = system.statistics();
    EXPECT_EQ(counts.submitted, counts.completed);
    EXPECT_EQ(counts.waiting, 0U);
    EXPECT_EQ(counts.queued, 0U);
    EXPECT_EQ(counts.running, 0U);
}

/// @brief Verify failed fan in waits for all prerequisites and skips once.
TEST_F(job_system_fixture, failed_fan_in_waits_for_all_prerequisites_and_skips_once)
{
    job_graph graph;
    const auto held = graph.add("held",
                                [&]
                                {
                                    gate.wait();
                                });
    const auto failed =
        graph.add("failed",
                  []() noexcept
                  {
                      return job_result::failure(job_failure{job_errc::callback_failed, 1});
                  });
    const auto also_failed =
        graph.add("also failed",
                  []() noexcept
                  {
                      return job_result::failure(job_failure{job_errc::callback_failed, 2});
                  });
    std::atomic<int> forbidden{0};
    const auto join = graph.add("join",
                                [&]
                                {
                                    ++forbidden;
                                });
    EXPECT_TRUE(graph.precedes(held, join).has_value());
    EXPECT_TRUE(graph.precedes(failed, join).has_value());
    EXPECT_TRUE(graph.precedes(also_failed, join).has_value());
    const auto execution = system.submit_graph(graph);
    std::promise<void> observed;
    auto ready = observed.get_future();
    const auto observer = system.submit(
        [&]
        {
            observed.set_value();
        });
    EXPECT_EQ(ready.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    EXPECT_EQ(execution.status(join), job_status::pending);
    EXPECT_EQ(system.statistics().waiting, 1U);
    gate.open();
    EXPECT_FALSE(system.wait_result(execution).has_value());
    EXPECT_EQ(execution.status(join), job_status::skipped);
    EXPECT_EQ(forbidden.load(), 0);
    // Signalling from the observer body does not publish its scheduler completion.
    // Graph completion joins only graph nodes, not this independent observer.
    ASSERT_TRUE(system.wait_result(observer).has_value());
    const auto counts = system.statistics();
    EXPECT_EQ(counts.failed, 2U);
    EXPECT_EQ(counts.skipped, 1U);
    EXPECT_EQ(counts.completed, 5U);
}
} // namespace atlas::jobs::tests
