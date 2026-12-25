/** @file @brief Attachment initialization, compatibility, read-only depth and admission bounds. */
#include "checked_error.hpp"
#include "pass_test_support.hpp"

namespace atlas::renderer::tests
{
/// @brief Explicit resource states must match the capabilities fixed at allocation.
TEST_F(pass_test, rejects_incompatible_states_and_depth_upload)
{
    triangle();
    const auto depth_result = resources.try_create_texture({16, 16, texture_role::depth_target});
    ASSERT_TRUE(depth_result.has_value());
    const auto depth = *depth_result.value_if();
    const auto sampled_result = resources.try_create_texture({16, 16});
    ASSERT_TRUE(sampled_result.has_value());
    const auto sampled = *sampled_result.value_if();
    EXPECT_EQ(error_of(resources.try_transition(geometry, resource_state::render_target)),
              resource_errc::invalid_role);
    EXPECT_EQ(error_of(resources.try_transition(sampled, resource_state::render_target)),
              resource_errc::invalid_role);
    EXPECT_EQ(error_of(resources.try_transition(target, resource_state::depth_write)),
              resource_errc::invalid_role);
    EXPECT_EQ(error_of(resources.try_transition(depth, resource_state::shader_read)),
              resource_errc::invalid_role);
    const std::array<std::byte, std::size_t{16} * 16 * 4> bytes{};
    EXPECT_EQ(error_of(resources.try_upload(depth, bytes)), resource_errc::invalid_role);
}

/// @brief Color roles, matching depth extents and normalized clear values are validated first.
TEST_F(pass_test, rejects_invalid_attachments)
{
    auto description = pass();
    const auto created_texture = resources.try_create_texture({16, 16});
    ASSERT_TRUE(created_texture.has_value());
    description.color.target = *created_texture.value_if();
    const std::array sampled{description};
    EXPECT_EQ(error_of(renderer.try_submit(frame_plan{sampled})), recording_errc::rejected_frame);
    description = pass();
    const auto created_texture_2 =
        resources.try_create_texture({8, 16, texture_role::depth_target});
    ASSERT_TRUE(created_texture_2.has_value());
    description.depth = depth_attachment{*created_texture_2.value_if()};
    const std::array mismatch{description};
    EXPECT_EQ(error_of(renderer.try_submit(frame_plan{mismatch})), recording_errc::rejected_frame);
    const auto created_texture_3 =
        resources.try_create_texture({16, 16, texture_role::depth_target});
    ASSERT_TRUE(created_texture_3.has_value());
    description.depth = depth_attachment{*created_texture_3.value_if(), load_action::clear, 2};
    const std::array invalid_depth{description};
    EXPECT_EQ(error_of(renderer.try_submit(frame_plan{invalid_depth})),
              recording_errc::rejected_frame);
    description = pass();
    description.color.clear_color[0] = -1;
    const std::array invalid_color{description};
    EXPECT_EQ(error_of(renderer.try_submit(frame_plan{invalid_color})),
              recording_errc::rejected_frame);
    const auto initialized = resources.try_ready(target);
    ASSERT_TRUE(initialized.has_value());
    EXPECT_FALSE(*initialized.value_if());
}

/// @brief Oversized frames fail on CPU without allocating unbounded native descriptor heaps.
TEST_F(pass_test, rejects_pass_and_draw_limits)
{
    triangle();
    pass_renderer bounded{resources, {1, 1, 1, 1}};
    auto description = pass();
    const auto replacement_pipeline = bounded.try_create_pipeline({});
    ASSERT_NE(replacement_pipeline.value_if(), nullptr);
    description.draws[0].pipeline = *replacement_pipeline.value_if();
    const std::array too_many_passes{description, description};
    EXPECT_EQ(error_of(bounded.try_submit(frame_plan{too_many_passes})),
              recording_errc::rejected_frame);
    description.draws.push_back(description.draws[0]);
    const std::array too_many_draws{description};
    EXPECT_EQ(error_of(bounded.try_submit(frame_plan{too_many_draws})),
              recording_errc::rejected_frame);
    const auto initialized_2 = resources.try_ready(target);
    ASSERT_TRUE(initialized_2.has_value());
    EXPECT_FALSE(*initialized_2.value_if());
}

/// @brief Read-only depth compares against the clear value without writing nearer geometry.
TEST_F(pass_test, read_only_depth_preserves_clear_value)
{
    triangle({1, 0, 0, 1}, 0.25F);
    const auto near_geometry = geometry;
    triangle({0, 0, 1, 1}, 0.75F);
    pipeline_description depth;
    depth.depth = depth_mode::read_only;
    auto description = pass();
    const auto attachment_result =
        resources.try_create_texture({16, 16, texture_role::depth_target});
    ASSERT_TRUE(attachment_result.has_value());
    const auto attachment = *attachment_result.value_if();
    description.depth = depth_attachment{attachment};
    const auto compiled_pipeline = renderer.try_create_pipeline(depth);
    ASSERT_NE(compiled_pipeline.value_if(), nullptr);
    description.draws[0].pipeline = *compiled_pipeline.value_if();
    auto first = description.draws[0];
    first.vertices = near_geometry;
    description.draws.insert(description.draws.begin(), first);
    const std::array passes{description};
    ASSERT_TRUE(renderer.try_submit(frame_plan{passes}).has_value());
    EXPECT_EQ(pixel(8, 8), (std::array<unsigned, 4>{0, 0, 255, 255}));
    const auto bytes_result = resources.try_readback(attachment);
    ASSERT_TRUE(bytes_result.has_value());
    const auto& bytes = *bytes_result.value_if();
    float stored = 0;
    std::memcpy(&stored, bytes.data(), sizeof(stored));
    EXPECT_FLOAT_EQ(stored, 1);
}
} // namespace atlas::renderer::tests
