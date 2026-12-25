/** @file @brief Stable FIFO transfers preserve ready graph ownership without heap sentinels. */
#include "../../libs/jobs/src/prepared_queue.hpp"
#include <gtest/gtest.h>
#include <vector>

namespace atlas::jobs::tests
{
/// @brief Arbitrary graph-node transfer preserves both queues' FIFO order and stable payloads.
TEST(prepared_queue_tests, transfers_middle_head_tail_and_singleton_without_relocating_values)
{
    detail::prepared_queue<int> source, destination;
    for (int value = 0; value < 5; ++value)
    {
        ASSERT_NE(source.emplace_back(value), nullptr);
    }

    ASSERT_NE(destination.emplace_back(-1), nullptr);
    const auto middle = std::next(source.begin(), 2);
    const auto* address = &*middle;
    destination.take(source, middle);
    EXPECT_EQ((std::vector<int>{source.begin(), source.end()}), (std::vector{0, 1, 3, 4}));
    destination.take(source, source.begin());
    destination.take(source, source.last());
    EXPECT_EQ(source.size(), 2U);
    destination.take(source, source.last());
    destination.take(source, source.begin());
    EXPECT_TRUE(source.empty());
    EXPECT_EQ(source.size(), 0U);
    EXPECT_EQ((std::vector<int>{destination.begin(), destination.end()}),
              (std::vector{-1, 2, 0, 4, 3, 1}));
    EXPECT_EQ(&*middle, address);
    EXPECT_EQ(*middle, 2);
    ASSERT_NE(source.emplace_back(9), nullptr);
    destination.append(source);
    EXPECT_TRUE(source.empty());
    EXPECT_EQ(destination.size(), 7U);
    const auto& immutable = destination;
    EXPECT_EQ((std::vector<int>{immutable.begin(), immutable.end()}),
              (std::vector{-1, 2, 0, 4, 3, 1, 9}));
}

/// @brief Moving queues retires old ownership once and leaves reusable empty sources.
TEST(prepared_queue_tests, move_assignment_retires_old_values_and_reuses_empty_queues)
{
    detail::prepared_queue<std::shared_ptr<int>> source, destination;
    ASSERT_NE(source.emplace_back(std::make_shared<int>(42)), nullptr);
    auto old = std::make_shared<int>(7);
    const std::weak_ptr<int> retired = old;
    ASSERT_NE(destination.emplace_back(std::move(old)), nullptr);
    destination = std::move(source);
    EXPECT_TRUE(retired.expired());
    // Queue moves explicitly empty the source and permit immediate reuse; exercise that contract.
    // NOLINTBEGIN(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    EXPECT_TRUE(source.empty());
    EXPECT_EQ(source.size(), 0U);
    EXPECT_EQ(*destination.front(), 42);
    detail::prepared_queue<std::shared_ptr<int>> moved{std::move(destination)};
    EXPECT_TRUE(destination.empty());
    ASSERT_NE(destination.emplace_back(std::make_shared<int>(9)), nullptr);
    // NOLINTEND(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    moved.append(destination);
    moved.clear();
    EXPECT_TRUE(moved.empty());
    ASSERT_NE(moved.emplace_back(std::make_shared<int>(1)), nullptr);
    EXPECT_EQ(moved.size(), 1U);
}

/// @brief Storage failure never changes a prepared queue's links or count.
TEST(prepared_queue_tests, failed_node_allocation_preserves_existing_entries)
{
    /// @brief A nonmovable callback-like value exposes accidental payload relocation.
    struct value
    {
        value() = default;            ///< Prepare in place without requiring any relocation.
        value(const value&) = delete; ///< Queue publication must not copy payloads.
        value& operator=(const value&) = delete; ///< Queue publication must not assign payloads.
    };

    detail::prepared_queue<value> queue, destination;
    auto* first = queue.emplace_back();
    ASSERT_NE(first, nullptr);
    {
        const detail::preparation_limit limit{0};
        EXPECT_EQ(queue.emplace_back(), nullptr);
    }
    EXPECT_EQ(queue.size(), 1U);
    EXPECT_EQ(&queue.front(), first);
    destination.append(queue);
    EXPECT_EQ(&destination.front(), first);
    EXPECT_TRUE(queue.empty());
}

/// @brief Clearing deep queues is iterative and leaves fresh head/tail/count state.
TEST(prepared_queue_tests, deep_cleanup_is_iterative_and_reusable)
{
    detail::prepared_queue<int> queue;
    for (int value = 0; value < 100000; ++value)
    {
        ASSERT_NE(queue.emplace_back(value), nullptr);
    }

    queue.clear();
    EXPECT_TRUE(queue.empty());
    EXPECT_EQ(queue.size(), 0U);
    ASSERT_NE(queue.emplace_back(7), nullptr);
    EXPECT_EQ(queue.front(), 7);
    EXPECT_EQ(*queue.last(), 7);
}
} // namespace atlas::jobs::tests
