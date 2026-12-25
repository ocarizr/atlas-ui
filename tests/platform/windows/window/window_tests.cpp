/** @file @brief Native client extents, close isolation and owner-thread contracts. */
#include <atlas/window/window.hpp>
#include <gtest/gtest.h>
#include <thread>

namespace atlas::window::tests
{
/// @brief Hidden clients report physical dimensions even before any show message.
TEST(native_window_tests, creates_and_resizes_hidden_client)
{
    window target{{"Hidden client", 173, 97, false}};
    ASSERT_TRUE(target.valid());
    EXPECT_EQ(target.state().width, 173U);
    EXPECT_EQ(target.state().height, 97U);
    EXPECT_GT(target.state().dpi_scale, 0);
    ASSERT_TRUE(target.resize(251, 139).ok());
    EXPECT_EQ(target.poll_events().width, 251U);
    EXPECT_EQ(target.state().height, 139U);
    EXPECT_EQ(target.resize(0, 1).code, window_errc::invalid_extent);
    EXPECT_EQ(target.state().width, 251U);
}

/// @brief Closing one window cannot enqueue process-wide termination for another.
TEST(native_window_tests, close_is_local_and_foreign_thread_access_fails)
{
    window first{{"First", 80, 60, false}};
    window second{{"Second", 80, 60, false}};
    ASSERT_TRUE(first.valid());
    ASSERT_TRUE(second.valid());
    const auto before = first.state();
    std::jthread task{[&first]
                      {
                          EXPECT_EQ(first.request_close().code, window_errc::wrong_thread);
                          const auto batch = first.take_input();
                          ASSERT_NE(batch.error_if(), nullptr);
                          EXPECT_EQ(batch.error_if()->code, window_errc::wrong_thread);
                          EXPECT_EQ(first.cancel_close().code, window_errc::wrong_thread);
                          EXPECT_EQ(first.wait_for_events(0).code, window_errc::wrong_thread);
                          EXPECT_EQ(first.resize(128, 128).code, window_errc::wrong_thread);
                          EXPECT_EQ(first.state().error.code, window_errc::wrong_thread);
                          EXPECT_EQ(first.poll_events().error.code, window_errc::wrong_thread);
                          EXPECT_EQ(first.share_presentation().error().code,
                                    window_errc::wrong_thread);
                      }};
    task.join();
    EXPECT_EQ(first.state().width, before.width);
    EXPECT_EQ(first.state().height, before.height);
    EXPECT_FALSE(first.state().close_requested);
    ASSERT_TRUE(first.request_close().ok());
    EXPECT_TRUE(first.poll_events().close_requested);
    EXPECT_FALSE(second.poll_events().close_requested);
}

/// @brief Invalid UTF-8 cannot be silently substituted in a native title.
TEST(native_window_tests, rejects_invalid_utf8_title)
{
    window target{{std::string(1, static_cast<char>(0xff))}};
    ASSERT_FALSE(target.valid());
    EXPECT_EQ(target.error().code, window_errc::invalid_title);
    EXPECT_NE(target.error().native_code, 0U);
}

/// @brief Save failure can cancel a native close and restore the published presentation state.
TEST(native_window_tests, cancelled_close_restores_owner_and_presentation_state)
{
    window target{{"Recoverable close", 80, 60, false}};
    ASSERT_TRUE(target.valid());
    const auto lease = target.share_presentation();
    ASSERT_TRUE(target.request_close().ok());
    ASSERT_TRUE(lease.state().close_requested);
    ASSERT_TRUE(target.cancel_close().ok());
    EXPECT_FALSE(target.poll_events().close_requested);
    EXPECT_FALSE(lease.state().close_requested);
    ASSERT_TRUE(target.resize(251, 139).ok());
    EXPECT_EQ(target.state().width, 251U);
}
} // namespace atlas::window::tests
