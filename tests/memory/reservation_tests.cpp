/** @file @brief Bounded admission and exact ownership of caller-supplied storage. */
#include <atlas/memory/reservation.hpp>
#include <gtest/gtest.h>
#include <limits>
#include <optional>
#include <thread>

namespace atlas::memory::tests
{
/// @brief Moving the lease cannot let its previous owner release a later reservation.
TEST(reservation_tests, transfers_exclusive_aligned_storage_and_returns_it_once)
{
    alignas(64) std::byte storage[96]{};
    reservation_buffer buffer{std::span{storage}.subspan(1)};
    std::optional<reservation> next;
    {
        auto first = buffer.try_reserve(32, 64);
        ASSERT_TRUE(first.has_value());
        {
            auto moved = std::move(first);
            auto bytes = moved.value_if()->bytes();
            ASSERT_EQ(bytes.data(), storage + 64);
            ASSERT_EQ(bytes.size(), 32U);
            bytes.front() = std::byte{42};
            auto busy = buffer.try_reserve(1, 1);
            ASSERT_NE(busy.error_if(), nullptr);
            EXPECT_EQ(busy.error_if()->code, reservation_errc::busy);
            EXPECT_EQ(buffer.reserved_bytes(), 32U);
            EXPECT_EQ(storage[64], std::byte{42});
        }
        EXPECT_EQ(buffer.reserved_bytes(), 0U);
        auto all = buffer.try_reserve(95, 1);
        ASSERT_TRUE(all.has_value());
        next.emplace(std::move(*all.value_if()));
    }
    EXPECT_EQ(buffer.reserved_bytes(), 95U);
    std::jthread release{[lease = std::move(*next)]
                         {
                             (void)lease;
                         }};
    release.join();
    EXPECT_EQ(buffer.reserved_bytes(), 0U);
}

/// @brief Inputs span byte arithmetic, alignment padding and exhausted capacity.
struct refusal
{
    std::size_t bytes;         ///< Requested payload size.
    std::size_t alignment;     ///< Required starting alignment.
    reservation_errc expected; ///< Error before any state change.
};

/// @brief Keep each refused admission isolated.
class refusal_tests : public testing::TestWithParam<refusal>
{
};

/// @brief The refusal preserves input details and does not retain capacity or write storage.
TEST_P(refusal_tests, declines_before_any_effect)
{
    alignas(64) std::byte storage[96]{};
    reservation_buffer buffer{std::span{storage}.subspan(1)};
    const auto request = GetParam();
    const auto attempt = buffer.try_reserve(request.bytes, request.alignment);
    const auto* error = attempt.error_if();
    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->code, request.expected);
    EXPECT_EQ(error->requested_bytes, request.bytes);
    EXPECT_EQ(error->alignment, request.alignment);
    EXPECT_EQ(buffer.reserved_bytes(), 0U);
    for (auto byte : storage)
    {
        EXPECT_EQ(byte, std::byte{});
    }

    EXPECT_TRUE(buffer.try_reserve(95, 1).has_value());
}

INSTANTIATE_TEST_SUITE_P(boundaries, refusal_tests,
                         testing::Values(refusal{0, 1, reservation_errc::invalid_size},
                                         refusal{std::numeric_limits<std::size_t>::max(), 1,
                                                 reservation_errc::invalid_size},
                                         refusal{1, 0, reservation_errc::invalid_alignment},
                                         refusal{1, 3, reservation_errc::invalid_alignment},
                                         refusal{96, 1, reservation_errc::exhausted},
                                         refusal{33, 64, reservation_errc::exhausted}));
} // namespace atlas::memory::tests
