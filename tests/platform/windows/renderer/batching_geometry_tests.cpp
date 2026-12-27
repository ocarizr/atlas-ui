/** @file @brief Geometry alternatives retain the same ordered triangles and exact attributes. */
#include "study.hpp"
#include <gtest/gtest.h>

namespace atlas::renderer::benchmarks
{
/// @brief Index reuse must not change triangle order, position, color or texture interpolation.
TEST(renderer_batching_geometry, indexed_triangles_match_expanded_painter_order)
{
    const auto expanded_result = prepare(strategy::adjacent, 65);
    ASSERT_NE(expanded_result.value_if(), nullptr);
    const auto& expanded = *expanded_result.value_if();
    const auto indexed_result = prepare(strategy::indexed, 65);
    ASSERT_NE(indexed_result.value_if(), nullptr);
    const auto& indexed = *indexed_result.value_if();
    ASSERT_EQ(indexed.indices.size(), expanded.vertices.size());
    ASSERT_EQ(indexed.vertices.size(), 65U * 4);
    for (std::size_t index = 0; index < expanded.vertices.size(); ++index)
    {
        ASSERT_LT(indexed.indices[index], indexed.vertices.size());
        const auto& actual = indexed.vertices[indexed.indices[index]];
        const auto& expected = expanded.vertices[index];
        EXPECT_EQ(actual.position, expected.position);
        EXPECT_EQ(actual.color, expected.color);
        EXPECT_EQ(actual.uv, expected.uv);
    }
}

/// @brief The compact rectangle ABI reconstructs each original triangle in original order.
TEST(renderer_batching_geometry, instance_rectangles_reconstruct_expanded_triangles)
{
    const auto expanded_result = prepare(strategy::packets, 4096);
    ASSERT_NE(expanded_result.value_if(), nullptr);
    const auto& expanded = *expanded_result.value_if();
    const auto instances_result = prepare(strategy::instanced, 4096);
    ASSERT_NE(instances_result.value_if(), nullptr);
    const auto& instances = *instances_result.value_if();
    ASSERT_EQ(instances.vertices.size(), 4096U);
    for (std::size_t index = 0; index < expanded.vertices.size(); ++index)
    {
        const auto& instance = instances.vertices[index / 6];
        const auto& expected = expanded.vertices[index];
        EXPECT_EQ(instance.position[0] + expected.uv[0] * instance.uv[0], expected.position[0]);
        EXPECT_EQ(instance.position[1] + expected.uv[1] * instance.uv[1], expected.position[1]);
        EXPECT_EQ(instance.position[2], expected.position[2]);
        EXPECT_EQ(instance.color, expected.color);
    }
}

/// @brief Reject unbounded or empty fixtures before native allocations or submission.
TEST(renderer_batching_geometry, rejects_empty_and_oversized_workloads)
{
    const auto empty = prepare(strategy::adjacent, 0);
    ASSERT_NE(empty.error_if(), nullptr);
    EXPECT_EQ(*empty.error_if(), study_errc::invalid_geometry);
    const auto oversized = prepare(strategy::indexed, 4097);
    ASSERT_NE(oversized.error_if(), nullptr);
    EXPECT_EQ(*oversized.error_if(), study_errc::invalid_geometry);
    const auto single = prepare(strategy::instanced, 1);
    ASSERT_NE(single.value_if(), nullptr);
    EXPECT_EQ(single.value_if()->vertices.size(), 1U);
}
} // namespace atlas::renderer::benchmarks
