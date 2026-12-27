/** @file @brief Pixel-level WARP validation of generic ordered render passes. */
#include "checked_error.hpp"
#include "pass_test_support.hpp"
#include "submission_checks.hpp"

namespace atlas::renderer::tests
{
/// @brief Rendered attachments become initialized readable GPU data.
TEST_F(pass_test, clears_and_draws_offscreen_triangle)
{
    triangle();
    const std::array passes{pass()};
    ASSERT_TRUE(
        atlas::renderer::tests::completed(resources, renderer.try_submit(frame_plan{passes})));
    EXPECT_EQ(pixel(8, 8), (std::array<unsigned, 4>{255, 0, 0, 255}));
}

/// @brief Scissor preserves the clear color outside the selected pixel rectangle.
TEST_F(pass_test, scissor_clips_draw)
{
    triangle();
    auto description = pass();
    description.draws[0].scissor = pixel_rectangle{0, 0, 8, 16};
    const std::array passes{description};
    ASSERT_TRUE(renderer.try_submit(frame_plan{passes}).has_value());
    EXPECT_EQ(pixel(2, 8)[0], 255U);
    EXPECT_EQ(pixel(12, 8)[0], 0U);
}

/// @brief Invalid later packets never submit valid earlier passes.
TEST_F(pass_test, whole_frame_rejection_has_no_gpu_or_resource_side_effects)
{
    auto first = pass();
    auto second = first;
    second.color.target.generation++;
    const auto before = detail::device_access::try_retain(graphics);
    const auto native = std::static_pointer_cast<detail::native_device>(before);
    const auto fence = native->next_fence;
    const std::array passes{first, second};
    EXPECT_EQ(error_of(renderer.try_submit(frame_plan{passes})), recording_errc::rejected_frame);
    EXPECT_EQ(native->next_fence, fence);
    const auto initialized = resources.try_ready(target);
    ASSERT_TRUE(initialized.has_value());
    EXPECT_FALSE(*initialized.value_if());
    const auto scheduled = resources.try_state(target);
    ASSERT_TRUE(scheduled.has_value());
    EXPECT_EQ(*scheduled.value_if(), resource_state::copy_destination);
}

/// @brief Loads cannot read never initialized attachment data.
TEST_F(pass_test, rejects_uninitialized_load)
{
    auto description = pass();
    description.color.load = load_action::load;
    const std::array passes{description};
    EXPECT_EQ(error_of(renderer.try_submit(frame_plan{passes})), recording_errc::rejected_frame);
}

/// @brief Shader compilation errors do not consume a reusable pipeline slot.
TEST_F(pass_test, compilation_failure_does_not_publish_pipeline)
{
    pipeline_description description;
    description.program = shader_program::custom;
    description.source = "invalid hlsl";
    EXPECT_EQ(error_of(renderer.try_create_pipeline(description)),
              resource_errc::shader_compilation);
    const auto retry = renderer.try_create_pipeline({});
    ASSERT_NE(retry.value_if(), nullptr);
    EXPECT_NE(retry.value_if()->owner, 0U);
}

/// @brief A stored target can be sampled by a later pass without a CPU wait.
TEST_F(pass_test, samples_previous_pass_output_in_submission_order)
{
    triangle({1, 1, 1, 1});
    const auto source_result = resources.try_create_texture({16, 16, texture_role::color_target});
    ASSERT_TRUE(source_result.has_value());
    const auto source = *source_result.value_if();
    auto first = pass();
    first.color.target = source;
    first.color.clear_color = {0, 1, 0, 1};
    first.draws.clear();
    auto second = pass();
    pipeline_description textured;
    textured.program = shader_program::textured;
    const auto compiled_pipeline = renderer.try_create_pipeline(textured);
    ASSERT_NE(compiled_pipeline.value_if(), nullptr);
    second.draws[0].pipeline = *compiled_pipeline.value_if();
    const auto created_view = resources.try_create_view(source);
    ASSERT_TRUE(created_view.has_value());
    second.draws[0].texture = *created_view.value_if();
    const std::array passes{first, second};
    ASSERT_TRUE(renderer.try_submit(frame_plan{passes}).has_value());
    EXPECT_EQ(pixel(8, 8), (std::array<unsigned, 4>{0, 255, 0, 255}));
}

/// @brief Discarded contents cannot satisfy a later pass's load contract.
TEST_F(pass_test, rejects_load_after_discard_before_submission)
{
    auto first = pass();
    first.color.store = store_action::discard;
    auto second = pass();
    second.color.load = load_action::load;
    const std::array passes{first, second};
    EXPECT_EQ(error_of(renderer.try_submit(frame_plan{passes})), recording_errc::rejected_frame);
    const auto initialized_2 = resources.try_ready(target);
    ASSERT_TRUE(initialized_2.has_value());
    EXPECT_FALSE(*initialized_2.value_if());
}

/// @brief The same allocation cannot be read through an SRV while used as a color output.
TEST_F(pass_test, rejects_attachment_feedback)
{
    triangle();
    pipeline_description textured;
    textured.program = shader_program::textured;
    auto description = pass();
    const auto compiled_pipeline = renderer.try_create_pipeline(textured);
    ASSERT_NE(compiled_pipeline.value_if(), nullptr);
    description.draws[0].pipeline = *compiled_pipeline.value_if();
    const auto created_view_2 = resources.try_create_view(target);
    ASSERT_TRUE(created_view_2.has_value());
    description.draws[0].texture = *created_view_2.value_if();
    const std::array passes{description};
    EXPECT_EQ(error_of(renderer.try_submit(frame_plan{passes})), recording_errc::rejected_frame);
}

/// @brief Alpha composition preserves destination contribution.
TEST_F(pass_test, blends_straight_alpha)
{
    triangle({1, 0, 0, 0.5F});
    pipeline_description alpha;
    alpha.blend = blend_mode::straight_alpha;
    auto description = pass();
    description.color.clear_color = {0, 0, 1, 1};
    const auto compiled_pipeline = renderer.try_create_pipeline(alpha);
    ASSERT_NE(compiled_pipeline.value_if(), nullptr);
    description.draws[0].pipeline = *compiled_pipeline.value_if();
    const std::array passes{description};
    ASSERT_TRUE(renderer.try_submit(frame_plan{passes}).has_value());
    const auto value = pixel(8, 8);
    EXPECT_NEAR(value[0], 128, 1);
    EXPECT_NEAR(value[2], 128, 1);
    EXPECT_EQ(value[3], 255U);
}

/// @brief Depth testing rejects geometry behind a nearer initialized depth value.
TEST_F(pass_test, depth_attachment_rejects_occluded_geometry)
{
    triangle();
    pipeline_description depth;
    depth.depth = depth_mode::read_write;
    auto description = pass();
    const auto created_texture = resources.try_create_texture({16, 16, texture_role::depth_target});
    ASSERT_TRUE(created_texture.has_value());
    description.depth = depth_attachment{*created_texture.value_if(), load_action::clear, 0.25F};
    const auto compiled_pipeline = renderer.try_create_pipeline(depth);
    ASSERT_NE(compiled_pipeline.value_if(), nullptr);
    description.draws[0].pipeline = *compiled_pipeline.value_if();
    const std::array passes{description};
    ASSERT_TRUE(renderer.try_submit(frame_plan{passes}).has_value());
    EXPECT_EQ(pixel(8, 8), (std::array<unsigned, 4>{0, 0, 0, 255}));
    EXPECT_EQ(error_of(resources.try_create_view(description.depth->target)),
              resource_errc::invalid_description);
}

/// @brief A nearer primitive writes depth, rejecting a later farther primitive.
TEST_F(pass_test, depth_writes_preserve_near_geometry)
{
    triangle({1, 0, 0, 1}, 0.25F);
    const auto near_geometry = geometry;
    triangle({0, 0, 1, 1}, 0.75F);
    pipeline_description depth;
    depth.depth = depth_mode::read_write;
    auto description = pass();
    const auto created_texture_2 =
        resources.try_create_texture({16, 16, texture_role::depth_target});
    ASSERT_TRUE(created_texture_2.has_value());
    description.depth = depth_attachment{*created_texture_2.value_if()};
    const auto compiled_pipeline = renderer.try_create_pipeline(depth);
    ASSERT_NE(compiled_pipeline.value_if(), nullptr);
    description.draws[0].pipeline = *compiled_pipeline.value_if();
    auto first = description.draws[0];
    first.vertices = near_geometry;
    description.draws.insert(description.draws.begin(), first);
    const std::array passes{description};
    ASSERT_TRUE(renderer.try_submit(frame_plan{passes}).has_value());
    EXPECT_EQ(pixel(8, 8), (std::array<unsigned, 4>{255, 0, 0, 255}));
}

/// @brief A later color load preserves existing data while composing premultiplied color.
TEST_F(pass_test, loads_previous_color_and_blends_premultiplied_alpha)
{
    triangle({0.5F, 0, 0, 0.5F});
    auto first = pass();
    first.draws.clear();
    first.color.clear_color = {0, 0, 1, 1};
    auto second = pass();
    second.color.load = load_action::load;
    pipeline_description alpha;
    alpha.blend = blend_mode::premultiplied_alpha;
    const auto compiled_pipeline = renderer.try_create_pipeline(alpha);
    ASSERT_NE(compiled_pipeline.value_if(), nullptr);
    second.draws[0].pipeline = *compiled_pipeline.value_if();
    const std::array passes{first, second};
    ASSERT_TRUE(renderer.try_submit(frame_plan{passes}).has_value());
    const auto value = pixel(8, 8);
    EXPECT_NEAR(value[0], 128, 1);
    EXPECT_NEAR(value[2], 128, 1);
    EXPECT_EQ(value[3], 255U);
}

/// @brief Successful discard invalidates subsequent readiness and diagnostic readback.
TEST_F(pass_test, discard_invalidates_stored_contents)
{
    auto description = pass();
    description.color.store = store_action::discard;
    const std::array passes{description};
    ASSERT_TRUE(
        atlas::renderer::tests::completed(resources, renderer.try_submit(frame_plan{passes})));
    const auto initialized_3 = resources.try_ready(target);
    ASSERT_TRUE(initialized_3.has_value());
    EXPECT_FALSE(*initialized_3.value_if());
    EXPECT_EQ(error_of(resources.try_readback(target)), resource_errc::uninitialized);
}

/// @brief A viewport limits transformed primitive placement independently of scissor.
TEST_F(pass_test, viewport_limits_draw_region)
{
    triangle();
    auto description = pass();
    description.draws[0].viewport = pixel_viewport{0, 0, 8, 16};
    const std::array passes{description};
    ASSERT_TRUE(renderer.try_submit(frame_plan{passes}).has_value());
    EXPECT_EQ(pixel(2, 8)[0], 255U);
    EXPECT_EQ(pixel(12, 8)[0], 0U);
}

/// @brief Copy rendered output to a real swapchain without a CPU readback upload cycle.
TEST_F(pass_test, presents_rendered_target_and_preserves_source_state)
{
    window::window window{{"Pass output", 160, 120, false}};
    const auto extent = window.state();
    ASSERT_TRUE(resources.try_release(target).has_value());
    ASSERT_TRUE(resources.try_collect().has_value());
    const auto created_texture_3 =
        resources.try_create_texture({extent.width, extent.height, texture_role::color_target});
    ASSERT_TRUE(created_texture_3.has_value());
    target = *created_texture_3.value_if();
    triangle();
    const std::array passes{pass()};
    ASSERT_TRUE(renderer.try_submit(frame_plan{passes}).has_value());
    presentation_surface surface{graphics, window, {2, false}};
    const auto result_result = surface.try_present(resources, target);
    ASSERT_TRUE(result_result.has_value());
    const auto result = *result_result.value_if();
    EXPECT_TRUE(result == frame_result::presented || result == frame_result::occluded);
    const auto captured_result = surface.try_readback_last_frame();
    ASSERT_TRUE(captured_result.has_value());
    const auto captured = *captured_result.value_if();
    EXPECT_EQ(captured.rgba[(static_cast<std::size_t>(8) * extent.width + 8) * 4], 255U);
    const auto scheduled_2 = resources.try_state(target);
    ASSERT_TRUE(scheduled_2.has_value());
    EXPECT_EQ(*scheduled_2.value_if(), resource_state::render_target);
}

/// @brief Pipeline and resource retirement cannot reuse storage while a queued frame uses it.
TEST_F(pass_test, retains_resources_and_pipeline_until_fence_completion)
{
    pass_renderer bounded{resources, {1, 2, 8, 1}};
    triangle();
    auto description = pass();
    const auto reserved_pipeline = bounded.try_create_pipeline({});
    ASSERT_NE(reserved_pipeline.value_if(), nullptr);
    const auto held = *reserved_pipeline.value_if();
    description.draws[0].pipeline = held;
    const std::array passes{description};
    gpu_gate gate{graphics};
    ASSERT_TRUE(gate.ready());
    const auto done = bounded.try_submit(frame_plan{passes});
    ASSERT_NE(done.value_if(), nullptr);
    ASSERT_TRUE(bounded.try_release(held).has_value());
    ASSERT_TRUE(resources.try_release(geometry).has_value());
    ASSERT_TRUE(resources.try_release(target).has_value());
    ASSERT_TRUE(bounded.try_collect().has_value());
    ASSERT_TRUE(resources.try_collect().has_value());
    EXPECT_EQ(error_of(bounded.try_create_pipeline({})), resource_errc::capacity_exceeded);
    EXPECT_EQ(error_of(bounded.try_submit(frame_plan{passes})), recording_errc::rejected_frame);
    const auto occupancy = resources.try_statistics();
    ASSERT_TRUE(occupancy.has_value());
    EXPECT_EQ(occupancy.value_if()->retired_resources, 2U);
    gate.open();
    ASSERT_TRUE(resources.try_wait(*done.value_if()).has_value());
    ASSERT_TRUE(bounded.try_collect().has_value());
    const auto occupancy_2 = resources.try_statistics();
    ASSERT_TRUE(occupancy_2.has_value());
    EXPECT_EQ(occupancy_2.value_if()->retired_resources, 0U);
    const auto replacement_pipeline = bounded.try_create_pipeline({});
    ASSERT_NE(replacement_pipeline.value_if(), nullptr);
    const auto reused = *replacement_pipeline.value_if();
    EXPECT_EQ(reused.index, held.index);
    EXPECT_NE(reused.generation, held.generation);
}
} // namespace atlas::renderer::tests
