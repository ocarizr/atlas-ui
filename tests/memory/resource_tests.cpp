/** @file @brief Common allocation contracts across configured system and mimalloc backends. */
#include <atlas/memory/memory_resource.hpp>
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>
#include <optional>
#include <utility>

namespace atlas::memory::tests
{
/// @brief Observe ownership/accounting with a fresh resource per test.
class resource_test : public ::testing::Test
{
  protected:
    /// @brief Enabled counters make cleanup observable without assuming allocator internals.
    memory_resource resource{{true}};
};

/// @brief The moved-from result cannot release storage while the new owner is using it.
TEST_F(resource_test, accounts_for_transferred_allocation_once)
{
    static_assert(noexcept(resource.try_allocate(1024)));
    std::optional<allocation> moved;
    {
        auto first = resource.try_allocate(1024);
        ASSERT_TRUE(first.has_value());
        auto bytes = first.value_if()->bytes();
        ASSERT_EQ(bytes.size(), 1024U);
        bytes.back() = std::byte{25};
        moved.emplace(std::move(*first.value_if()));
    }
    EXPECT_EQ(resource.statistics().live_requested_bytes, 1024U);
    ASSERT_EQ(moved->bytes().size(), 1024U);
    EXPECT_EQ(moved->bytes().back(), std::byte{25});
    moved.reset();
    const auto report = resource.statistics();
    EXPECT_EQ(report.live_requested_bytes, 0);
    EXPECT_EQ(report.allocation_calls, 1U);
    EXPECT_EQ(report.deallocation_calls, 1U);
    EXPECT_EQ(report.peak_requested_bytes, 1024U);
}

/// @brief Disabled instrumentation avoids updates to shared counters on the hot path.
TEST(resource_policy_tests, counters_are_opt_in)
{
    memory_resource resource;
    ASSERT_TRUE(resource.try_allocate(64, 64).has_value());
    EXPECT_EQ(resource.statistics().allocation_calls, 0);
    EXPECT_EQ(resource.statistics().live_requested_bytes, 0);
    EXPECT_EQ(resource.backend_name(), ATLAS_EXPECTED_MEMORY_BACKEND);
}

/// @brief Different accounting resources cannot be used interchangeably for PMR deallocation.
TEST_F(resource_test, equality_preserves_resource_identity)
{
    const memory_resource other{{true}};
    EXPECT_TRUE(resource.is_equal(resource));
    EXPECT_FALSE(resource.is_equal(other));
}

/// @brief Reject malformed requests before entering a vendor allocator or changing counters.
TEST_F(resource_test, refuses_invalid_requests_without_disturbing_live_allocations)
{
    auto live = resource.try_allocate(8);
    ASSERT_TRUE(live.has_value());
    const auto large = resource.try_allocate(std::numeric_limits<std::size_t>::max(), 64);
    ASSERT_NE(large.error_if(), nullptr);
    EXPECT_EQ(*large.error_if(), allocation_errc::invalid_size);
    const auto unaligned = resource.try_allocate(1, 3);
    ASSERT_NE(unaligned.error_if(), nullptr);
    EXPECT_EQ(*unaligned.error_if(), allocation_errc::invalid_alignment);
    const auto report = resource.statistics();
    EXPECT_EQ(report.allocation_calls, 1U);
    EXPECT_EQ(report.deallocation_calls, 0U);
    EXPECT_EQ(report.live_requested_bytes, 8U);
    EXPECT_EQ(report.peak_requested_bytes, 8U);
}

/// @brief Size/alignment combinations include zero bytes and over-aligned payloads.
class aligned_resource_test
    : public resource_test,
      public ::testing::WithParamInterface<std::tuple<std::size_t, std::size_t>>
{
};

/// @brief Allocations satisfy the caller's alignment and can be released with their original size.
TEST_P(aligned_resource_test, preserves_alignment_and_zero_size_cleanup)
{
    const auto& parameters = GetParam();
    const auto size = std::get<0>(parameters);
    const auto alignment = std::get<1>(parameters);
    {
        auto attempt = resource.try_allocate(size, alignment);
        ASSERT_TRUE(attempt.has_value());
        const auto bytes = attempt.value_if()->bytes();
        EXPECT_EQ(bytes.size(), size);
        ASSERT_NE(bytes.data(), nullptr);
        EXPECT_EQ(reinterpret_cast<std::uintptr_t>(bytes.data()) % alignment, 0);
    }
    EXPECT_EQ(resource.statistics().live_requested_bytes, 0);
    EXPECT_EQ(resource.statistics().allocation_calls, 1);
    EXPECT_EQ(resource.statistics().deallocation_calls, 1);
}

INSTANTIATE_TEST_SUITE_P(boundaries, aligned_resource_test,
                         ::testing::Combine(::testing::Values(std::size_t{0}, std::size_t{1},
                                                              std::size_t{65536}),
                                            ::testing::Values(std::size_t{1}, std::size_t{8},
                                                              std::size_t{64}, std::size_t{4096})));
} // namespace atlas::memory::tests
