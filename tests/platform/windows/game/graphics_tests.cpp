/** @file @brief Exercise the game presentation policy on a WARP surface. */
#include "graphics_handler.hpp"
#include <gtest/gtest.h>
#include <memory_resource>

namespace atlas::application::tests
{
/// @brief Inactive windows skip rendering while missing content still presents a clear frame.
TEST(game_graphics, skips_inactive_windows_and_clears_without_content)
{
    jobs::job_system workers{2};
    window::window target{{"Game handoff", 160, 120, false}};
    presentation_feedback feedback;
    graphics_handler handler{workers, target.share_presentation(),
                             true,    std::make_shared<std::pmr::synchronized_pool_resource>(),
                             {},      feedback,
                             false};
    const auto packet = std::make_shared<const ui_images::frame_payload>(
        ui::layout_rect{0, 0, 160, 120}, std::vector<ui::paint_quad>(1));
    ASSERT_TRUE(handler.render({1, {160, 120, 1, true}, packet}));
    ASSERT_TRUE(handler.render({2, {160, 120, 1, false, true}, packet}));
    ASSERT_TRUE(handler.render({3, {0, 120}, packet}));
    ASSERT_TRUE(handler.render({4, {160, 0}, packet}));
    EXPECT_EQ(feedback.result.load(), renderer::frame_result::suspended);
    ASSERT_TRUE(handler.render({5, {160, 120}}));
    EXPECT_EQ(feedback.result.load(), renderer::frame_result::presented);
    EXPECT_EQ(feedback.presented.load(), 0U);
    ASSERT_TRUE(handler.drain());
    ASSERT_TRUE(handler.shutdown());
}
} // namespace atlas::application::tests
