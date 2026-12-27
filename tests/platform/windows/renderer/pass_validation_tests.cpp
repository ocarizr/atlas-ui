/** @file @brief Rejected draw packets and bounded pass admission preserve queue state. */
#include "checked_error.hpp"
#include "pass_test_support.hpp"
#include "submission_checks.hpp"
#include <future>
#include <limits>

namespace atlas::renderer::tests
{
/// @brief Named independent input mutations sharing the same validity baseline.
enum class invalid_draw_case : std::uint8_t
{
    stale_pipeline,      ///< Invalid pipeline generation.
    stale_vertices,      ///< Invalid vertex generation.
    empty_draw,          ///< Empty triangle list.
    incomplete_triangle, ///< Incomplete primitive.
    oversized_draw,      ///< Buffer bounds exceeded.
    oversized_first,     ///< Starting vertex beyond storage.
    nonfinite_transform, ///< Nonfinite transform coefficient.
    nonfinite_tint,      ///< Nonfinite color multiplier.
    reversed_scissor,    ///< Reversed pixel rectangle.
    oversized_scissor,   ///< Scissor exceeds attachment.
    invalid_viewport,    ///< Negative or nonfinite viewport.
    unexpected_texture,  ///< Colored pipeline consumes no texture.
    incompatible_depth   ///< Pipeline and pass depth formats differ.
};

/// @brief One isolated device per invalid input variation.
class invalid_draw_test : public pass_test, public ::testing::WithParamInterface<invalid_draw_case>
{
};

/// @brief Invalid packets are rejected before queue signals or attachment initialization.
TEST_P(invalid_draw_test, rejects_without_submission)
{
    triangle();
    auto description = pass();
    auto& draw = description.draws[0];
    auto expected = frame_errc::invalid_vertices;
    switch (GetParam())
    {
        case invalid_draw_case::stale_pipeline:
            expected = frame_errc::invalid_handle;
            ++draw.pipeline.generation;
            break;
        case invalid_draw_case::stale_vertices:
            expected = frame_errc::invalid_handle;
            ++draw.vertices.generation;
            break;
        case invalid_draw_case::empty_draw:
            draw.vertex_count = 0;
            break;
        case invalid_draw_case::incomplete_triangle:
            draw.vertex_count = 2;
            break;
        case invalid_draw_case::oversized_draw:
            draw.vertex_count = 6;
            break;
        case invalid_draw_case::oversized_first:
            draw.first_vertex = UINT32_MAX;
            break;
        case invalid_draw_case::nonfinite_transform:
            expected = frame_errc::invalid_constants;
            draw.transform[0] = std::numeric_limits<float>::infinity();
            break;
        case invalid_draw_case::nonfinite_tint:
            expected = frame_errc::invalid_constants;
            draw.tint[0] = std::numeric_limits<float>::quiet_NaN();
            break;
        case invalid_draw_case::reversed_scissor:
            expected = frame_errc::invalid_scissor;
            draw.scissor = pixel_rectangle{8, 0, 2, 16};
            break;
        case invalid_draw_case::oversized_scissor:
            expected = frame_errc::invalid_scissor;
            draw.scissor = pixel_rectangle{0, 0, 17, 16};
            break;
        case invalid_draw_case::invalid_viewport:
            expected = frame_errc::invalid_viewport;
            draw.viewport = pixel_viewport{-1, 0, 16, 16};
            break;
        case invalid_draw_case::unexpected_texture:
        {
            expected = frame_errc::unexpected_texture;
            const auto created_view = resources.try_create_view(target);
            ASSERT_TRUE(created_view.has_value());
            draw.texture = *created_view.value_if();
            break;
        }
        case invalid_draw_case::incompatible_depth:
        {
            expected = frame_errc::incompatible_depth;
            const auto created_texture =
                resources.try_create_texture({16, 16, texture_role::depth_target});
            ASSERT_TRUE(created_texture.has_value());
            description.depth = depth_attachment{*created_texture.value_if()};
            break;
        }
    }

    const auto native = std::static_pointer_cast<detail::native_device>(
        detail::device_access::try_retain(graphics));
    const auto before = native->next_fence;
    const std::array passes{description};
    const auto rejected = renderer.validate_frame(frame_plan{passes});
    ASSERT_NE(rejected.error_if(), nullptr);
    EXPECT_EQ(*rejected.error_if(), expected);
    EXPECT_EQ(error_of(renderer.try_submit(frame_plan{passes})), recording_errc::rejected_frame);
    EXPECT_EQ(native->next_fence, before);
    const auto initialized = resources.try_ready(target);
    ASSERT_TRUE(initialized.has_value());
    EXPECT_FALSE(*initialized.value_if());
}

INSTANTIATE_TEST_SUITE_P(
    invalid_packets, invalid_draw_test,
    ::testing::Values(invalid_draw_case::stale_pipeline, invalid_draw_case::stale_vertices,
                      invalid_draw_case::empty_draw, invalid_draw_case::incomplete_triangle,
                      invalid_draw_case::oversized_draw, invalid_draw_case::oversized_first,
                      invalid_draw_case::nonfinite_transform, invalid_draw_case::nonfinite_tint,
                      invalid_draw_case::reversed_scissor, invalid_draw_case::oversized_scissor,
                      invalid_draw_case::invalid_viewport, invalid_draw_case::unexpected_texture,
                      invalid_draw_case::incompatible_depth));

/// @brief Repeat validation after unchanged, sparse and fully dirty caller descriptions.
class dirty_frame_test : public pass_test, public ::testing::WithParamInterface<unsigned>
{
};

/// @brief A late invalid draw cannot publish earlier passes or poison a retained snapshot.
TEST_P(dirty_frame_test, late_failure_preserves_pixels_and_snapshot_reuse)
{
    triangle();
    auto first = pass();
    const auto packet = first.draws.front();
    first.draws.assign(64, packet);
    auto second = first;
    second.color.load = load_action::load;
    std::array descriptions{first, second};
    const frame_plan original{descriptions};
    ASSERT_TRUE(atlas::renderer::tests::completed(resources, renderer.try_submit(original)));
    const auto reference_result = resources.try_readback(target);
    ASSERT_TRUE(reference_result.has_value());
    const auto& reference = *reference_result.value_if();
    for (unsigned index = 0; index < GetParam(); ++index)
    {
        descriptions.back().draws[index].tint[0] = 0.5F;
    }

    ASSERT_TRUE(atlas::renderer::tests::completed(resources,
                                                  renderer.try_submit(frame_plan{descriptions})));
    EXPECT_NEAR(pixel(8, 8)[0], GetParam() == 64 ? 128 : 255, 1);
    const auto updated_result = resources.try_readback(target);
    ASSERT_TRUE(updated_result.has_value());
    const auto& updated = *updated_result.value_if();

    // The first pass would visibly change the target if validation partially submitted it.
    descriptions.front().color.clear_color = {0, 1, 0, 1};
    descriptions.front().draws.clear();
    descriptions.back().draws.back().vertex_count = 2;
    const frame_plan invalid{descriptions};
    const auto native = std::static_pointer_cast<detail::native_device>(
        detail::device_access::try_retain(graphics));
    const auto before = native->next_fence;
    const auto previous_state_result = resources.try_state(target);
    ASSERT_TRUE(previous_state_result.has_value());
    const auto previous_state = *previous_state_result.value_if();
    EXPECT_TRUE(renderer.validate_frame(original).has_value());
    const auto error = renderer.validate_frame(invalid);
    ASSERT_NE(error.error_if(), nullptr);
    EXPECT_EQ(*error.error_if(), frame_errc::invalid_vertices);
    EXPECT_EQ(error_of(renderer.try_submit(invalid)), recording_errc::rejected_frame);
    EXPECT_EQ(native->next_fence, before);
    const auto scheduled = resources.try_state(target);
    ASSERT_TRUE(scheduled.has_value());
    EXPECT_EQ(*scheduled.value_if(), previous_state);
    const auto initialized_2 = resources.try_ready(target);
    ASSERT_TRUE(initialized_2.has_value());
    EXPECT_TRUE(*initialized_2.value_if());
    const auto readback = resources.try_readback(target);
    ASSERT_TRUE(readback.has_value());
    EXPECT_EQ(*readback.value_if(), updated);
    ASSERT_TRUE(atlas::renderer::tests::completed(resources, renderer.try_submit(original)));
    const auto readback_2 = resources.try_readback(target);
    ASSERT_TRUE(readback_2.has_value());
    EXPECT_EQ(*readback_2.value_if(), reference);
    EXPECT_FLOAT_EQ(original.passes().back().draws.back().tint[0], 1.0F);
}

INSTANTIATE_TEST_SUITE_P(dirty_descriptions, dirty_frame_test, ::testing::Values(0U, 1U, 64U));

/// @brief Frame admission fails without waiting when the bounded queue is occupied.
TEST_F(pass_test, rejects_frame_capacity_then_reuses_completed_slot)
{
    pass_renderer bounded{resources, {1, 1, 1, 1}};
    const std::array passes{pass()};
    gpu_gate gate{graphics};
    ASSERT_TRUE(gate.ready());
    const auto first = bounded.try_submit(frame_plan{passes});
    ASSERT_NE(first.value_if(), nullptr);
    EXPECT_EQ(error_of(bounded.try_submit(frame_plan{passes})), recording_errc::capacity_exceeded);
    gate.open();
    ASSERT_TRUE(resources.try_wait(*first.value_if()).has_value());
    const auto accepted = bounded.try_submit(frame_plan{passes});
    ASSERT_NE(accepted.value_if(), nullptr);
    EXPECT_TRUE(resources.try_wait(*accepted.value_if()).has_value());
}

/// @brief Every public operation rejects execution outside its device coordinator.
TEST_F(pass_test, rejects_foreign_thread)
{
    const std::array passes{pass()};
    auto result = std::async(
        std::launch::async,
        [&]
        {
            EXPECT_EQ(error_of(renderer.try_create_pipeline({})), resource_errc::wrong_thread);
            EXPECT_EQ(error_of(renderer.try_collect()), resource_errc::wrong_thread);
            EXPECT_EQ(error_of(renderer.try_gpu_timing()), resource_errc::wrong_thread);
            EXPECT_EQ(error_of(renderer.try_last_recording()), resource_errc::wrong_thread);
            EXPECT_EQ(error_of(renderer.validate_frame(frame_plan{passes})),
                      frame_errc::wrong_thread);
            EXPECT_EQ(error_of(renderer.try_submit(frame_plan{passes})),
                      recording_errc::wrong_thread);
        });
    result.get();
}

/// @brief Pipeline identity never crosses a renderer registry even on the same device.
TEST_F(pass_test, rejects_foreign_pipeline_and_stale_descriptor)
{
    triangle();
    pass_renderer other{resources};
    auto description = pass();
    const auto foreign_pipeline = other.try_create_pipeline({});
    ASSERT_NE(foreign_pipeline.value_if(), nullptr);
    description.draws[0].pipeline = *foreign_pipeline.value_if();
    const std::array foreign{description};
    EXPECT_EQ(error_of(renderer.try_submit(frame_plan{foreign})), recording_errc::rejected_frame);
    pipeline_description textured;
    textured.program = shader_program::textured;
    const auto compiled_pipeline = renderer.try_create_pipeline(textured);
    ASSERT_NE(compiled_pipeline.value_if(), nullptr);
    description.draws[0].pipeline = *compiled_pipeline.value_if();
    const auto created_view_2 = resources.try_create_view(target);
    ASSERT_TRUE(created_view_2.has_value());
    description.draws[0].texture = *created_view_2.value_if();
    ASSERT_TRUE(resources.try_release(description.draws[0].texture).has_value());
    const std::array stale{description};
    EXPECT_EQ(error_of(renderer.try_submit(frame_plan{stale})), recording_errc::rejected_frame);
}
} // namespace atlas::renderer::tests
