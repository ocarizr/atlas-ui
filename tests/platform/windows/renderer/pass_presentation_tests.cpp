/** @file @brief Presentation rejection and suspension never submit partial GPU work. */
#include "pass_test_support.hpp"
#include "submission_checks.hpp"

namespace atlas::renderer::tests
{
/// @brief Swapchain copies preserve already encoded RGB without a second transfer function.
TEST_F(pass_test, presents_srgb_bytes_to_the_swapchain)
{
    window::window window{{"sRGB presentation", 160, 120, false}};
    const auto extent = window.state();
    const auto created_texture = resources.try_create_texture(
        {extent.width, extent.height, texture_role::color_target, texture_format::rgba8_srgb});
    ASSERT_TRUE(created_texture.has_value());
    target = *created_texture.value_if();
    const auto lease = window.share_presentation();
    const auto invalid = presentation_surface::try_create(graphics, lease, {1, false});
    ASSERT_NE(invalid.error_if(), nullptr);
    EXPECT_EQ(*invalid.error_if(), device_errc::invalid_options);
    const auto created = presentation_surface::try_create(graphics, lease, {2, false});
    ASSERT_NE(created.value_if(), nullptr);
    auto& surface = **created.value_if();
    auto draw = pass();
    draw.color.clear_color = {0.5F, 0, 0, 1};
    const std::array passes{draw};
    ASSERT_TRUE(renderer.try_submit(frame_plan{passes}).has_value());
    const auto presented = surface.try_present(resources, target);
    ASSERT_NE(presented.value_if(), nullptr);
    const auto result = *presented.value_if();
    EXPECT_TRUE(result == frame_result::presented || result == frame_result::occluded);
    const auto readback = surface.try_readback_last_frame();
    ASSERT_TRUE(readback.has_value());
    EXPECT_NEAR(readback.value_if()->rgba.front(), 188, 1);
    const auto scheduled = resources.try_state(target);
    ASSERT_TRUE(scheduled.has_value());
    EXPECT_EQ(*scheduled.value_if(), resource_state::render_target);
}

/// @brief Neither uninitialized input nor a mismatched extent can reach a copy command.
TEST_F(pass_test, presentation_rejects_uninitialized_and_mismatched_source)
{
    window::window window{{"Presentation inputs", 160, 120, false}};
    presentation_surface surface{graphics, window, {2, false}};
    const auto uninitialized = surface.try_present(resources, target);
    ASSERT_NE(uninitialized.error_if(), nullptr);
    EXPECT_EQ(*uninitialized.error_if(), resource_errc::uninitialized);
    const std::array passes{pass()};
    ASSERT_TRUE(
        atlas::renderer::tests::completed(resources, renderer.try_submit(frame_plan{passes})));
    const auto native = std::static_pointer_cast<detail::native_device>(
        detail::device_access::try_retain(graphics));
    const auto before = native->next_fence;
    const auto size = surface.try_present(resources, target);
    ASSERT_NE(size.error_if(), nullptr);
    EXPECT_EQ(*size.error_if(), resource_errc::invalid_description);
    EXPECT_EQ(native->next_fence, before);
    const auto submitted_count = surface.try_submitted_frames();
    ASSERT_TRUE(submitted_count.has_value());
    EXPECT_EQ(*submitted_count.value_if(), 0U);
}

/// @brief Device provenance is checked before native resource resolution.
TEST_F(pass_test, presentation_rejects_foreign_device)
{
    const std::array passes{pass()};
    ASSERT_TRUE(
        atlas::renderer::tests::completed(resources, renderer.try_submit(frame_plan{passes})));
    device other{{adapter_preference::software}};
    window::window window{{"Foreign device", 160, 120, false}};
    presentation_surface surface{other, window, {2, false}};
    const auto other_device = surface.try_present(resources, target);
    ASSERT_NE(other_device.error_if(), nullptr);
    EXPECT_EQ(*other_device.error_if(), resource_errc::invalid_handle);
    const auto submitted_count_2 = surface.try_submitted_frames();
    ASSERT_TRUE(submitted_count_2.has_value());
    EXPECT_EQ(*submitted_count_2.value_if(), 0U);
    ASSERT_TRUE(other.try_wait_idle().has_value());
    const auto errors = other.try_debug_error_count();
    ASSERT_TRUE(errors.has_value());
    EXPECT_EQ(*errors.value_if(), 0U);
}

/// @brief Zero extents and a native close are non-submitting presentation outcomes.
TEST_F(pass_test, presentation_skips_suspended_and_closed_surface)
{
    const std::array passes{pass()};
    ASSERT_TRUE(
        atlas::renderer::tests::completed(resources, renderer.try_submit(frame_plan{passes})));
    window::window window{{"Suspended copy", 160, 120, false}};
    presentation_surface surface{graphics, window, {2, false}};
    ASSERT_TRUE(surface.try_resize({0, 0}).has_value());
    const auto native = std::static_pointer_cast<detail::native_device>(
        detail::device_access::try_retain(graphics));
    const auto before = native->next_fence;
    const auto shown = surface.try_present(resources, target);
    ASSERT_TRUE(shown.has_value());
    EXPECT_EQ(*shown.value_if(), frame_result::suspended);
    ASSERT_TRUE(window.request_close().ok());
    const auto shown_2 = surface.try_present(resources, target);
    ASSERT_TRUE(shown_2.has_value());
    EXPECT_EQ(*shown_2.value_if(), frame_result::surface_closed);
    const auto submitted_count_3 = surface.try_submitted_frames();
    ASSERT_TRUE(submitted_count_3.has_value());
    EXPECT_EQ(*submitted_count_3.value_if(), 0U);
    EXPECT_EQ(native->next_fence, before);
}

/// @brief Depth contents cannot be copied into an RGBA swapchain through the public API.
TEST_F(pass_test, presentation_rejects_depth_target)
{
    auto description = pass();
    const auto depth_result = resources.try_create_texture({16, 16, texture_role::depth_target});
    ASSERT_TRUE(depth_result.has_value());
    const auto depth = *depth_result.value_if();
    description.depth = depth_attachment{depth};
    const std::array passes{description};
    ASSERT_TRUE(
        atlas::renderer::tests::completed(resources, renderer.try_submit(frame_plan{passes})));
    window::window window{{"Depth input", 160, 120, false}};
    presentation_surface surface{graphics, window, {2, false}};
    const auto depth_target = surface.try_present(resources, depth);
    ASSERT_NE(depth_target.error_if(), nullptr);
    EXPECT_EQ(*depth_target.error_if(), resource_errc::invalid_role);
}
} // namespace atlas::renderer::tests
