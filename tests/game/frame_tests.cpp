/** @file @brief Game frames carry optional immutable image packets. */
#include "graphics_handler.hpp"
#include <gtest/gtest.h>
#include <type_traits>

namespace atlas::application::tests
{
using content = decltype(game_frames::snapshot::content); ///< Game packet owner.
static_assert(std::is_constructible_v<content, std::shared_ptr<const ui_images::frame_payload>>);
static_assert(!std::is_constructible_v<content, std::shared_ptr<const ui_renderer::frame_payload>>);

/// @brief Empty content is distinct from an admitted packet with no quads.
TEST(game_frame, distinguishes_absent_and_empty_geometry)
{
    game_frames::snapshot frame;
    EXPECT_FALSE(frame.content);
    const auto packet = std::make_shared<const ui_images::frame_payload>(
        ui::layout_rect{0, 0, 64, 64}, std::vector<ui::paint_quad>{});
    frame.content = packet;
    EXPECT_EQ(frame.content.get(), packet.get());
    EXPECT_TRUE(frame.content->geometry().quads.empty());
}
} // namespace atlas::application::tests
