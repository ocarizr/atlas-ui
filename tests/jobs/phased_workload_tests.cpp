/**
 * @file
 * @brief Behavioral coverage for phased workload with isolated scenario ownership and cleanup.
 */

#include "job_system_fixture.hpp"
#include "phased_workload.hpp"

namespace atlas::jobs::tests
{
/// @brief Scenario state for phased case, isolated per test and released through RAII.
struct phased_case
{
    /// @brief Scenario-owned workers used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    std::size_t workers;
    /// @brief Scenario-owned size used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    std::size_t size;
    /// @brief Scenario-owned grain used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    std::size_t grain;
    /// @brief Scenario-owned seed used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    std::uint64_t seed;
};

/// @brief Print a readable parameter-case description for GoogleTest failure diagnostics.
std::ostream& operator<<(std::ostream& output, const phased_case& value)
{
    return output << "workers=" << value.workers << ", size=" << value.size
                  << ", grain=" << value.grain << ", seed=" << value.seed;
}

/// @brief Scenario state for phased workload tests, isolated per test and released through RAII.
class phased_workload_tests : public testing::TestWithParam<phased_case>
{
};

/// @brief Verify incremental phases and ordered reduction match the sequential reference.
TEST_P(phased_workload_tests,
       incremental_phases_and_ordered_reduction_match_the_sequential_reference)
{
    const auto parameters = GetParam();
    job_system system{parameters.workers};
    auto state =
        workloads::prepare_workload({parameters.size, parameters.grain, 8, parameters.seed});
    const auto reference = workloads::sequential_reference(*state);
    std::vector<std::uint64_t> snapshot;
    snapshot.reserve(state->items.size());
    for (const auto& item : state->items)
    {
        snapshot.push_back(item.input);
    }

    const auto run = workloads::submit_workload(system.dispatcher(), state);
    ASSERT_TRUE(run.merge.wait_result().has_value());
    EXPECT_EQ(state->checksum, reference);
    EXPECT_EQ(state->mapped.load(), parameters.size);
    EXPECT_EQ(state->folded.load(), parameters.size);
    EXPECT_EQ(state->phase.load(), 3);
    EXPECT_EQ(system.statistics().waiting, 0U);
    for (std::size_t index = 0; index < state->items.size(); ++index)
    {
        EXPECT_EQ(state->items[index].input, snapshot[index]);
    }

    for (const auto& diagnostic : system.sanitizer_report().diagnostics)
    {
        EXPECT_NE(diagnostic.severity, diagnostic_severity::error);
    }
}

INSTANTIATE_TEST_SUITE_P(reproducible_batches, phased_workload_tests,
                         testing::Values(phased_case{1, 0, 8, 7}, phased_case{2, 0, 8, 7},
                                         phased_case{4, 0, 8, 7}, phased_case{1, 17, 1, 42},
                                         phased_case{2, 17, 1, 42}, phased_case{4, 17, 1, 42},
                                         phased_case{1, 257, 7, 2026}, phased_case{2, 257, 7, 2026},
                                         phased_case{4, 257, 7, 2026}, phased_case{1, 257, 512, 42},
                                         phased_case{4, 257, 512, 42}));

/// @brief Verify a failed phase drains children and never executes later phases.
TEST(phased_failure_tests, a_failed_phase_drains_children_and_never_executes_later_phases)
{
    job_system system{2};
    auto state = workloads::prepare_workload({257, 16, 4, 7, 33});
    const auto run = workloads::submit_workload(system.dispatcher(), state);
    const auto result = run.merge.wait_result();
    ASSERT_NE(result.error_if(), nullptr);
    EXPECT_EQ(result.error_if()->code, job_errc::callback_failed);
    EXPECT_EQ(result.error_if()->detail, 2U);
    EXPECT_EQ(run.map.status(), job_status::failed);
    EXPECT_EQ(run.fold.status(), job_status::skipped);
    EXPECT_EQ(run.merge.status(), job_status::skipped);
    EXPECT_EQ(state->phase.load(), 1);
    EXPECT_EQ(state->folded.load(), 0U);
    EXPECT_EQ(state->checksum, 0U);
    EXPECT_EQ(system.statistics().submitted, system.statistics().completed);
}

/// @brief Verify a completed batch cannot be reopened by a late submission.
TEST(phased_failure_tests, a_completed_batch_cannot_be_reopened_by_a_late_submission)
{
    job_system system{2};
    auto state = workloads::prepare_workload({17, 3, 4, 42});
    ASSERT_TRUE(
        workloads::submit_workload(system.dispatcher(), state).merge.wait_result().has_value());
    const auto checksum = state->checksum;
    const auto late = workloads::submit_workload(system.dispatcher(), state);
    const auto result = late.merge.wait_result();
    ASSERT_NE(result.error_if(), nullptr);
    EXPECT_EQ(result.error_if()->code, job_errc::callback_failed);
    EXPECT_EQ(result.error_if()->detail, 3U);
    EXPECT_EQ(late.fold.status(), job_status::skipped);
    EXPECT_EQ(state->checksum, checksum);
    EXPECT_EQ(state->phase.load(), 3);
}

/// @brief Invalid grain and rounds reject preparation before any tasks are submitted.
TEST(phased_failure_tests, invalid_workload_is_not_prepared)
{
    EXPECT_EQ(workloads::prepare_workload({1, 0, 1, 42}), nullptr);
    EXPECT_EQ(workloads::prepare_workload({1, 1, 0, 42}), nullptr);
}
} // namespace atlas::jobs::tests
