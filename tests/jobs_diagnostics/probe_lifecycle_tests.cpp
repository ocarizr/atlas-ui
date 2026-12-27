/** @file @brief Probe teardown closes its case runtime before borrowed outputs are destroyed. */
#include "../../benchmarks/jobs_diagnostics/producer_workload.hpp"
#include <gtest/gtest.h>

namespace atlas::jobs_diagnostics::tests
{
/// @brief Success and admission failure use isolated runtimes and producer-owned storage.
class probe_lifecycle_tests : public testing::TestWithParam<bool>
{
};

/// @brief No later work may be admitted after the probe has retired its borrowed outputs.
TEST_P(probe_lifecycle_tests, closes_runtime_before_releasing_results)
{
    jobs::job_system_options options;
    options.max_admission_records = GetParam() ? 1U : 0U;
    jobs::job_system pool{options};
    {
        benchmarks::detail::producers clients{pool, {1, 0}};
        const auto wave = clients.wave();
        if (GetParam())
        {
            ASSERT_NE(wave.error_if(), nullptr);
            EXPECT_EQ(wave.error_if()->code, jobs::job_errc::capacity_exceeded);
            EXPECT_EQ(pool.statistics().admission_records, 0U);
            EXPECT_EQ(pool.statistics().completed, pool.statistics().submitted);
        }
        else
        {
            EXPECT_TRUE(wave.has_value());
            EXPECT_TRUE(clients.wave().has_value());
        }
    }

    const auto retired = pool.statistics();
    EXPECT_EQ(retired.submitted, retired.completed);
    EXPECT_EQ(retired.admission_records, 0U);
    const auto late = pool.dispatcher().try_run("late",
                                                [](jobs::job_context&)
                                                {
                                                });
    const auto refusal = late.admission();
    ASSERT_NE(refusal.error_if(), nullptr);
    EXPECT_EQ(refusal.error_if()->code, jobs::job_errc::stopped);
    EXPECT_EQ(pool.statistics().submitted, retired.submitted);
    EXPECT_EQ(pool.statistics().admission_records, 0U);
}

INSTANTIATE_TEST_SUITE_P(overload, probe_lifecycle_tests, testing::Bool());

/// @brief An empty wave cannot report a timing sample or submit a task.
TEST(probe_lifecycle, rejects_zero_producers_before_startup)
{
    jobs::job_system pool{1};
    benchmarks::detail::producers clients{pool, {0, 0}};
    const auto rejected = clients.wave();
    ASSERT_NE(rejected.error_if(), nullptr);
    EXPECT_EQ(rejected.error_if()->code, jobs::job_errc::invalid_range);
    EXPECT_EQ(pool.statistics().submitted, 0U);
}
} // namespace atlas::jobs_diagnostics::tests
