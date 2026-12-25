/** @file @brief Main-owned windows publish immutable snapshots to another coordinator. */
#include "window_backend.hpp"
#include <atlas/window/window.hpp>
#include <gtest/gtest.h>
#include <thread>

namespace atlas::window::tests
{
/// @brief Snapshot consumers never inspect mutable WNDPROC storage on the render thread.
TEST(presentation_target_test, publishes_resize_and_close_across_threads)
{
    window target{{"Shared window", 80, 60, false}};
    ASSERT_TRUE(target.valid());
    const auto lease = target.share_presentation();
    ASSERT_TRUE(lease.valid());
    ASSERT_TRUE(target.resize(48, 32).ok());
    const auto owner_state = target.poll_events();
    std::jthread read{[&]
                      {
                          const auto size = lease.state();
                          EXPECT_EQ(size.width, owner_state.width);
                          EXPECT_EQ(size.height, owner_state.height);
                          EXPECT_FALSE(detail::window_access::retain(target));
                      }};
    read.join();
    ASSERT_TRUE(target.request_close().ok());
    std::jthread closed{[&]
                        {
                            EXPECT_TRUE(lease.state().close_requested);
                        }};
    closed.join();
}

/// @brief A moved-from target cannot supply a stale handle to a renderer.
TEST(presentation_target_test, reports_empty_after_move)
{
    window target{{"Moved lease", 80, 60, false}};
    ASSERT_TRUE(target.valid());
    auto source = target.share_presentation();
    const auto lease = std::move(source);
    EXPECT_TRUE(lease.valid());
    // The documented post-move state is observable and must reject native access.
    // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    EXPECT_FALSE(source.valid());
    EXPECT_EQ(source.state().error.code, window_errc::empty_target);
    EXPECT_TRUE(source.state().close_requested);
    EXPECT_FALSE(detail::window_access::retain(source));
}
} // namespace atlas::window::tests
