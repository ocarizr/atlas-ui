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
        if (GetParam())
        {
            EXPECT_THROW((void)clients.wave(), jobs::job_capacity_exceeded);
        }
        else
        {
            EXPECT_NO_THROW((void)clients.wave());
        }
    }

    const auto retired = pool.statistics();
    EXPECT_EQ(retired.submitted, retired.completed);
    EXPECT_EQ(retired.admission_records, 0U);
    EXPECT_THROW(pool.dispatcher().fence("late", {}), std::logic_error);
    EXPECT_EQ(pool.statistics().submitted, retired.submitted);
    EXPECT_EQ(pool.statistics().admission_records, 0U);
}

INSTANTIATE_TEST_SUITE_P(overload, probe_lifecycle_tests, testing::Bool());
} // namespace atlas::jobs_diagnostics::tests
