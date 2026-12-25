/** @file @brief Stable coarse recording partitions independent of graphics SDKs. */
#include "checked_error.hpp"
#include "recording_plan.hpp"
#include <array>
#include <gtest/gtest.h>
#include <limits>

namespace atlas::renderer::tests
{
/// @brief Invalid policy, empty frames and arithmetic overflow fail before partition allocation.
TEST(recording_plan_tests, reports_rejection_and_recovers_on_the_next_plan)
{
    const std::array<std::size_t, 1> valid{1};
    EXPECT_EQ(error_of(detail::plan_recording(valid, {0, 1})), recording_errc::invalid_policy);
    EXPECT_EQ(error_of(detail::plan_recording({}, {})), recording_errc::rejected_frame);
    const std::array<std::size_t, 2> overflow{std::numeric_limits<std::size_t>::max(), 1};
    EXPECT_EQ(error_of(detail::plan_recording(overflow, {})), recording_errc::capacity_exceeded);
    EXPECT_TRUE(detail::plan_recording(valid, {}).has_value());
}

/// @brief Small workloads keep the sequential path despite available workers.
TEST(recording_plan, small_frame_uses_one_batch)
{
    const std::array<std::size_t, 2> draws{1, 2};
    const auto result = detail::plan_recording(draws, {1024, 4});
    ASSERT_NE(result.value_if(), nullptr);
    EXPECT_EQ(result.value_if()->size(), 1U);
}

/// @brief One large pass can be partitioned without repeating its load or store operations.
TEST(recording_plan, partitions_single_pass_in_stable_order)
{
    const std::array<std::size_t, 1> draws{12};
    const auto planned = detail::plan_recording(draws, {3, 4});
    ASSERT_NE(planned.value_if(), nullptr);
    const auto& batches = *planned.value_if();
    ASSERT_EQ(batches.size(), 4U);
    for (std::size_t index = 0; index < batches.size(); ++index)
    {
        ASSERT_EQ(batches[index].size(), 1U);
        const auto& section = batches[index][0];
        EXPECT_EQ(section.pass, 0U);
        EXPECT_EQ(section.begin, index * 3);
        EXPECT_EQ(section.count, 3U);
        EXPECT_EQ(section.first, index == 0);
        EXPECT_EQ(section.last, index == 3);
    }
}

/// @brief Clear-only passes remain in order between draw ranges.
TEST(recording_plan, preserves_clear_only_passes_and_caps_batches)
{
    const std::array<std::size_t, 3> draws{5, 0, 7};
    const auto planned = detail::plan_recording(draws, {2, 2});
    ASSERT_NE(planned.value_if(), nullptr);
    const auto& batches = *planned.value_if();
    ASSERT_EQ(batches.size(), 2U);
    std::size_t count = 0;
    std::size_t clears = 0;
    for (const auto& batch : batches)
    {
        for (const auto& section : batch)
        {
            count += section.count;
            clears += section.pass == 1 ? 1 : 0;
        }
    }

    EXPECT_EQ(count, 12U);
    EXPECT_EQ(clears, 1U);
}
} // namespace atlas::renderer::tests
