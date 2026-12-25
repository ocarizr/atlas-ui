/** @file @brief Stable prepared-node transfer, reuse and nonrecursive retirement. */
#include "../../libs/jobs/src/prepared_chain.hpp"
#include <array>
#include <gtest/gtest.h>

namespace atlas::jobs::tests
{
/// @brief Publication moves ownership without relocating dependency/failure metadata.
TEST(prepared_chain_tests, fifo_transfer_preserves_addresses_and_reuses_empty_sources)
{
    detail::prepared_chain<std::unique_ptr<int>> source, destination;
    ASSERT_TRUE(source.push_back(std::make_unique<int>(1)));
    ASSERT_TRUE(source.push_back(std::make_unique<int>(2)));
    ASSERT_TRUE(destination.push_back(std::make_unique<int>(3)));
    auto* address = std::addressof(source.front());
    destination.take_front(source);
    auto transferred = destination.begin();
    ++transferred;
    EXPECT_EQ(std::addressof(*transferred), address);
    destination.append(source);
    EXPECT_TRUE(source.empty());
    ASSERT_TRUE(source.push_back(std::make_unique<int>(4)));
    destination.append(source);
    auto moved = std::move(destination);
    // Chain moves explicitly empty the source; verify that contract and immediate reuse.
    // NOLINTBEGIN(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    EXPECT_TRUE(destination.empty());
    ASSERT_TRUE(destination.push_back(std::make_unique<int>(5)));
    // NOLINTEND(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    moved.append(destination);
    const std::array expected{3, 1, 2, 4, 5};
    std::size_t index = 0;
    for (const auto& value : moved)
    {
        ASSERT_LT(index, expected.size());
        EXPECT_EQ(*value, expected[index++]);
    }

    EXPECT_EQ(index, expected.size());
}

namespace
{
/// @brief One owned value observes destruction without shared mutable state between tests.
struct retirement
{
    std::size_t* retired; ///< Counter outlives every chain retaining a value.

    ~retirement()
    {
        ++*retired;
    } ///< Report exactly one final ownership release.
};
} // namespace

/// @brief Large fan-out cannot overflow the stack while releasing a unique forward chain.
TEST(prepared_chain_tests, deep_retirement_is_iterative_and_clear_allows_reuse)
{
    constexpr std::size_t count = 100000;
    std::size_t retired = 0;
    {
        detail::prepared_chain<std::unique_ptr<retirement>> links;
        for (std::size_t index = 0; index < count; ++index)
        {
            ASSERT_TRUE(links.push_back(std::make_unique<retirement>(&retired)));
        }

        links.clear();
        EXPECT_TRUE(links.empty());
        EXPECT_EQ(retired, count);
        ASSERT_TRUE(links.push_back(std::make_unique<retirement>(&retired)));
    }
    EXPECT_EQ(retired, count + 1);
}

/// @brief Move assignment releases previous ownership and leaves the source independently usable.
TEST(prepared_chain_tests, move_assignment_retires_destination_once)
{
    std::size_t retired = 0;
    {
        detail::prepared_chain<std::unique_ptr<retirement>> source, destination;
        ASSERT_TRUE(source.push_back(std::make_unique<retirement>(&retired)));
        ASSERT_TRUE(destination.push_back(std::make_unique<retirement>(&retired)));
        destination = std::move(source);
        EXPECT_EQ(retired, 1U);
        // Move assignment also guarantees an empty source that accepts new nodes.
        // NOLINTBEGIN(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
        EXPECT_TRUE(source.empty());
        ASSERT_TRUE(source.push_back(std::make_unique<retirement>(&retired)));
        // NOLINTEND(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    }
    EXPECT_EQ(retired, 3U);
}
} // namespace atlas::jobs::tests
