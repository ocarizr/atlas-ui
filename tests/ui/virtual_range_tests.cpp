/**
 * @file
 * @brief Shared vertical visible-range admission does not realize logical source rows.
 */
#include <atlas/ui/virtual_range.hpp>
#include <atlas/ui/virtual_source.hpp>
#include <gtest/gtest.h>
#include <limits>

namespace atlas::ui::tests
{
/// @brief Geometry is half-open; overscan is admitted independently from visible intersections.
TEST(virtual_range, AdmitsHalfOpenVisibleRowsAndOverscan)
{
    const fixed_item_source source{{100, 10}};
    const auto first = visible_vertical_range(source, 0, 20, 1, 8);
    EXPECT_EQ(first.first, 0);
    EXPECT_EQ(first.last, 3);
    const auto moved = visible_vertical_range(source, 20, 20, 1, 8);
    EXPECT_EQ(moved.first, 1);
    EXPECT_EQ(moved.last, 5);
    EXPECT_EQ(moved.size(), 4);
}

/// @brief A hidden viewport and an empty source never admit overscan-only widgets.
TEST(virtual_range, ZeroHeightAndEmptySourcesAreEmpty)
{
    const fixed_item_source source{{100, 10}};
    EXPECT_EQ(visible_vertical_range(source, 20, 0, 2, 8).size(), 0);
    const fixed_item_source empty{{0, 10}};
    EXPECT_EQ(visible_vertical_range(empty, 0, 100, 2, 8).size(), 0);
}

/// @brief Neither visible intersections nor overscan can silently truncate to the budget.
TEST(virtual_range, RejectsVisibleAndOverscanOverflow)
{
    const fixed_item_source source{{100, 10}};
    EXPECT_EQ(visible_vertical_range(source, 0, 90, 0, 8).status.code,
              frame_errc::capacity_exceeded);
    EXPECT_EQ(visible_vertical_range(source, 20, 70, 1, 8).status.code,
              frame_errc::capacity_exceeded);
}

/// @brief Invalid numeric input and admission policy fail before any source traversal.
TEST(virtual_range, RejectsInvalidWindowAndLimits)
{
    const fixed_item_source source{{100, 10}};
    EXPECT_EQ(visible_vertical_range(source, -1, 20, 0, 8).status.code,
              frame_errc::invalid_request);
    EXPECT_EQ(visible_vertical_range(source, 0, -1, 0, 8).status.code, frame_errc::invalid_request);
    EXPECT_EQ(
        visible_vertical_range(source, 0, std::numeric_limits<float>::infinity(), 0, 8).status.code,
        frame_errc::invalid_request);
    EXPECT_EQ(visible_vertical_range(source, 0, 20, 0, 0).status.code, frame_errc::invalid_request);
}
} // namespace atlas::ui::tests
