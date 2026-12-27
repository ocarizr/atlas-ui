/** @file @brief Game frames carry optional immutable image packets. */
#include "graphics_handler.hpp"
#include "renderer_options.hpp"
#include "ui_demo.hpp"
#include <gtest/gtest.h>
#include <type_traits>

namespace atlas::application::tests
{
/// @brief Runtime shutdown reports final input processing and command publication.
static_assert(std::is_same_v<decltype(std::declval<ui_demo&>().shutdown()), bool>);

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

/// @brief Invalid runtime argument combinations fail before mounting a catalog.
class invalid_launch
    : public ::testing::TestWithParam<std::pair<std::vector<const char*>, launch_errc>>
{
};

/// @brief Invalid CLI inputs retain their specific diagnostic without starting the host.
TEST_P(invalid_launch, reports_specific_admission_error)
{
    const auto& [arguments, expected] = GetParam();
    const auto parsed = parse_renderer_options(arguments, {});
    ASSERT_NE(parsed.error_if(), nullptr);
    EXPECT_EQ(*parsed.error_if(), expected);
}

INSTANTIATE_TEST_SUITE_P(
    startup, invalid_launch,
    ::testing::Values(
        invalid_launch::ParamType{{"--unknown"}, launch_errc::unknown_argument},
        invalid_launch::ParamType{{"--bundle"}, launch_errc::missing_value},
        invalid_launch::ParamType{{"--project", "a", "--project", "b"}, launch_errc::missing_value},
        invalid_launch::ParamType{{"--project", "a", "--bundle", "b"},
                                  launch_errc::conflicting_roots},
        invalid_launch::ParamType{{"--encrypted-project", "bad"}, launch_errc::invalid_identity},
        invalid_launch::ParamType{{"--startup-flow", "bad"}, launch_errc::invalid_identity},
        invalid_launch::ParamType{{"--bundle", "a"}, launch_errc::missing_startup}));

/// @brief A valid request preserves the user-selected external project path.
TEST(game_frame, accepts_project_and_software_graphics)
{
    const std::array arguments{"--project", "demo.yaml", "--warp"};
    const auto parsed = parse_renderer_options(arguments, {});
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed.value_if()->project, "demo.yaml");
    EXPECT_TRUE(parsed.value_if()->warp);
}
} // namespace atlas::application::tests
