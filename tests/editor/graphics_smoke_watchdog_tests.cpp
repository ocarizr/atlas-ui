/** @file @brief Deterministic smoke deadlines distinguish cold startup from stalled presentation.
 */
#include "graphics_smoke_watchdog.hpp"
#include <gtest/gtest.h>

namespace atlas::editor::tests
{
using namespace std::chrono_literals;

/// @brief Instrumented device and shader initialization may exceed the old total ten-second budget.
TEST(graphics_smoke_watchdog_test, allows_cold_initialization_but_bounds_first_presentation)
{
    const std::chrono::steady_clock::time_point start{};
    graphics_smoke_watchdog watchdog{start};
    EXPECT_FALSE(watchdog.expired(start + 14s, 0));
    EXPECT_FALSE(watchdog.expired(start + 29s, 0));
    EXPECT_TRUE(watchdog.expired(start + 30s, 0));
}

/// @brief A first presentation receives a full progress interval even after slow initialization.
TEST(graphics_smoke_watchdog_test, starts_stall_budget_from_observed_presentation)
{
    const std::chrono::steady_clock::time_point start{};
    graphics_smoke_watchdog watchdog{start};
    EXPECT_FALSE(watchdog.expired(start + 25s, 1));
    EXPECT_FALSE(watchdog.expired(start + 34s, 1));
    EXPECT_TRUE(watchdog.expired(start + 35s, 1));
}

/// @brief Main-thread polling cannot keep a stalled renderer alive indefinitely.
TEST(graphics_smoke_watchdog_test, repeated_count_does_not_refresh_deadline)
{
    const std::chrono::steady_clock::time_point start{};
    graphics_smoke_watchdog watchdog{start};
    EXPECT_FALSE(watchdog.expired(start + 1s, 1));
    EXPECT_FALSE(watchdog.expired(start + 7s, 1));
    EXPECT_TRUE(watchdog.expired(start + 11s, 1));
}

/// @brief Only a newly presented frame extends the progress interval.
TEST(graphics_smoke_watchdog_test, second_presentation_refreshes_stall_budget)
{
    const std::chrono::steady_clock::time_point start{};
    graphics_smoke_watchdog watchdog{start};
    EXPECT_FALSE(watchdog.expired(start + 25s, 1));
    EXPECT_FALSE(watchdog.expired(start + 34s, 2));
    EXPECT_FALSE(watchdog.expired(start + 43s, 2));
    EXPECT_TRUE(watchdog.expired(start + 44s, 2));
}

/// @brief Completed work wins over a delayed main-thread observation of the deadline.
TEST(graphics_smoke_watchdog_test, third_presentation_completes_even_after_delayed_poll)
{
    const std::chrono::steady_clock::time_point start{};
    graphics_smoke_watchdog watchdog{start};
    EXPECT_FALSE(watchdog.expired(start + 31s, 3));
}
} // namespace atlas::editor::tests
