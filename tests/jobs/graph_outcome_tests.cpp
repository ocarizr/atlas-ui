/**
 * @file
 * @brief Explicit graph outcomes, causal propagation and replay.
 */
#include <atlas/jobs/job_system.hpp>
#include <atomic>
#include <gtest/gtest.h>

namespace atlas::jobs::tests
{
/// @brief Only exact void and nonthrowing explicit callbacks can enter the erased queue.
template <typename F>
concept accepts_job = requires(job_system& pool, job_graph& graph, F function) {
    pool.submit(function);
    graph.add("test", function);
};

static_assert(accepts_job<void (*)()>);
static_assert(accepts_job<job_result (*)() noexcept>);
static_assert(!accepts_job<job_result (*)()>);
static_assert(!accepts_job<int (*)() noexcept>);

/// @brief Independent jobs retain explicit results through shutdown and release capacity once.
TEST(graph_outcomes, independent_result_survives_shutdown_and_releases_its_record)
{
    job_system_options options;
    options.max_admission_records = 1;
    job_system pool{options};
    auto job = pool.submit(
        []() noexcept
        {
            return job_result::failure(job_failure{job_errc::callback_failed, 37});
        });
    pool.shutdown();
    const auto result = pool.wait_result(job);
    ASSERT_NE(result.error_if(), nullptr);
    EXPECT_EQ(result.error_if()->detail, 37U);
    EXPECT_NE(result.error_if()->origin, 0U);
    EXPECT_EQ(pool.statistics().admission_records, 1U);
    job = {};
    EXPECT_EQ(pool.statistics().admission_records, 0U);
}

/// @brief A skipped path keeps the earliest real source even through a cancelled branch.
TEST(graph_outcomes, preserves_real_failure_across_joins_and_replay)
{
    job_system pool{4};
    job_graph graph;
    const auto cancelled =
        graph.add("cancel",
                  []() noexcept
                  {
                      return job_result::failure(job_failure{job_errc::cancelled, 1});
                  });
    const auto first =
        graph.add("first",
                  []() noexcept
                  {
                      return job_result::failure(job_failure{job_errc::callback_failed, 42, 999});
                  });
    const auto second =
        graph.add("second",
                  []() noexcept
                  {
                      return job_result::failure(job_failure{job_errc::callback_failed, 73});
                  });
    std::atomic<int> forbidden{};
    const auto blocked = graph.add("blocked",
                                   [&]
                                   {
                                       ++forbidden;
                                   });
    const auto leaf = graph.add("leaf",
                                [&]
                                {
                                    ++forbidden;
                                });
    EXPECT_TRUE(graph.precedes(second, blocked).has_value());
    EXPECT_TRUE(graph.precedes(first, blocked).has_value());
    EXPECT_TRUE(graph.precedes(cancelled, leaf).has_value());
    EXPECT_TRUE(graph.precedes(blocked, leaf).has_value());
    const auto execution = pool.submit_graph(graph);
    pool.shutdown();
    EXPECT_EQ(execution.status(cancelled), job_status::cancelled);
    EXPECT_EQ(execution.status(first), job_status::failed);
    EXPECT_EQ(execution.status(leaf), job_status::skipped);
    EXPECT_EQ(execution.failure_name(leaf), "first");
    EXPECT_EQ(forbidden.load(), 0);
    for (const auto& id : {first, blocked, leaf})
    {
        const auto result = execution.outcome(id);
        ASSERT_NE(result.error_if(), nullptr);
        EXPECT_EQ(result.error_if()->code, job_errc::callback_failed);
        EXPECT_EQ(result.error_if()->detail, 42U);
        EXPECT_EQ(result.error_if()->origin, first.id());
    }

    for (int replay = 0; replay < 2; ++replay)
    {
        const auto result = pool.wait_result(execution);
        ASSERT_NE(result.error_if(), nullptr);
        EXPECT_EQ(result.error_if()->origin, first.id());
    }

    EXPECT_EQ(pool.statistics().cancelled, 1U);
    EXPECT_EQ(pool.statistics().failed, 2U);
}
} // namespace atlas::jobs::tests
