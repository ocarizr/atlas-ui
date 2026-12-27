/** @file @brief Reference pixels and fence invariants for typed color and atlas resources. */
#include "checked_error.hpp"
#include "pass_test_support.hpp"
#include <algorithm>

namespace atlas::renderer::tests
{
/// @brief The same encoded input decodes differently according to its texture format.
TEST_F(pass_test, srgb_sampling_preserves_linear_alpha)
{
    triangle({1, 1, 1, 1});
    const auto linear_result = resources.try_create_texture({1, 1});
    ASSERT_TRUE(linear_result.has_value());
    const auto linear = *linear_result.value_if();
    const auto srgb_result =
        resources.try_create_texture({1, 1, texture_role::sampled, texture_format::rgba8_srgb});
    ASSERT_TRUE(srgb_result.has_value());
    const auto srgb = *srgb_result.value_if();
    const std::array texel{std::byte{128}, std::byte{128}, std::byte{128}, std::byte{128}};
    pipeline_description description;
    description.program = shader_program::textured;
    const auto compiled_pipeline = renderer.try_create_pipeline(description);
    ASSERT_NE(compiled_pipeline.value_if(), nullptr);
    pipeline = *compiled_pipeline.value_if();
    auto draw = pass();
    const auto sample = [&](texture_handle texture)
    {
        if (!resources.try_upload(texture, texel).has_value())
        {
            return false;
        }

        const auto created_view = resources.try_create_view(texture);
        if (!created_view.has_value())
        {
            return false;
        }

        draw.draws.front().texture = *created_view.value_if();
        const std::array passes{draw};
        return renderer.try_submit(frame_plan{passes}).has_value();
    };
    ASSERT_TRUE(sample(linear));
    EXPECT_EQ(pixel(4, 4), (std::array<unsigned, 4>{128, 128, 128, 128}));
    ASSERT_TRUE(sample(srgb));
    const auto decoded = pixel(4, 4);
    EXPECT_NEAR(decoded[0], 55, 1);
    EXPECT_EQ(decoded[0], decoded[1]);
    EXPECT_EQ(decoded[0], decoded[2]);
    EXPECT_EQ(decoded[3], 128U);
}

/// @brief Blend in linear space before storing sRGB bytes and linear alpha.
TEST_F(pass_test, srgb_attachment_blends_in_linear_space)
{
    const auto created_texture = resources.try_create_texture(
        {16, 16, texture_role::color_target, texture_format::rgba8_srgb});
    ASSERT_TRUE(created_texture.has_value());
    target = *created_texture.value_if();
    triangle({1, 1, 1, 0.5F});
    const std::array invalid{pass()};
    EXPECT_EQ(error_of(renderer.try_submit(frame_plan{invalid})), recording_errc::rejected_frame);
    const auto initialized = resources.try_ready(target);
    ASSERT_TRUE(initialized.has_value());
    EXPECT_FALSE(*initialized.value_if());
    const auto scheduled = resources.try_state(target);
    ASSERT_TRUE(scheduled.has_value());
    EXPECT_EQ(*scheduled.value_if(), resource_state::copy_destination);

    pipeline_description description;
    description.blend = blend_mode::straight_alpha;
    description.color_format = texture_format::rgba8_srgb;
    const auto compiled_pipeline = renderer.try_create_pipeline(description);
    ASSERT_NE(compiled_pipeline.value_if(), nullptr);
    pipeline = *compiled_pipeline.value_if();
    auto draw = pass();
    draw.color.clear_color[3] = 0;
    const std::array passes{draw};
    ASSERT_TRUE(renderer.try_submit(frame_plan{passes}).has_value());
    const auto result = pixel(4, 4);
    EXPECT_NEAR(result[0], 188, 1);
    EXPECT_EQ(result[0], result[1]);
    EXPECT_EQ(result[0], result[2]);
    EXPECT_NEAR(result[3], 128, 1);
}

/// @brief Coverage uses R8 as opacity and supports premultiplied blending with straight tint.
TEST_F(pass_test, atlas_coverage_matches_straight_and_premultiplied_blend)
{
    triangle({1, 0, 0, 0.5F});
    const auto atlas_result =
        resources.try_create_texture({1, 1, texture_role::sampled, texture_format::r8_unorm});
    ASSERT_TRUE(atlas_result.has_value());
    const auto atlas = *atlas_result.value_if();
    const std::array texel{std::byte{128}};
    ASSERT_TRUE(resources.try_upload(atlas, texel).has_value());
    const auto view_result = resources.try_create_view(atlas);
    ASSERT_TRUE(view_result.has_value());
    const auto view = *view_result.value_if();
    pipeline_description description;
    description.program = shader_program::coverage;
    for (const auto blend : {blend_mode::straight_alpha, blend_mode::premultiplied_alpha})
    {
        description.blend = blend;
        const auto compiled_pipeline = renderer.try_create_pipeline(description);
        ASSERT_NE(compiled_pipeline.value_if(), nullptr);
        pipeline = *compiled_pipeline.value_if();
        auto draw = pass();
        draw.color.clear_color[3] = 0;
        draw.draws.front().texture = view;
        const std::array passes{draw};
        ASSERT_TRUE(renderer.try_submit(frame_plan{passes}).has_value());
        EXPECT_EQ(pixel(4, 4), (std::array<unsigned, 4>{64, 0, 0, 64}));
    }
}

/// @brief Odd mip extents round down and each tight level is independently observable.
TEST_F(resource_test, mip_upload_is_atomic_and_readback_has_tight_rows)
{
    const auto atlas_result =
        resources.try_create_texture({7, 3, texture_role::sampled, texture_format::r8_unorm, 3});
    ASSERT_TRUE(atlas_result.has_value());
    const auto atlas = *atlas_result.value_if();
    std::array<std::byte, 25> texels{};
    for (std::size_t index = 0; index < texels.size(); ++index)
    {
        texels.at(index) = static_cast<std::byte>(index);
    }

    EXPECT_EQ(error_of(resources.try_upload(atlas, std::span{texels}.first(24))),
              resource_errc::invalid_payload);
    const auto initialized_2 = resources.try_ready(atlas);
    ASSERT_TRUE(initialized_2.has_value());
    EXPECT_FALSE(*initialized_2.value_if());
    const auto occupancy = resources.try_statistics();
    ASSERT_TRUE(occupancy.has_value());
    EXPECT_EQ(occupancy.value_if()->pending_transfers, 0U);
    const auto queued = resources.try_upload(atlas, texels);
    ASSERT_TRUE(queued.has_value());
    ASSERT_TRUE(resources.try_wait(*queued.value_if()).has_value());
    constexpr std::array<std::size_t, 4> offsets{0, 21, 24, 25};
    for (std::uint16_t mip = 0; mip < 3; ++mip)
    {
        const auto bytes_result = resources.try_readback(atlas, mip);
        ASSERT_TRUE(bytes_result.has_value());
        const auto& bytes = *bytes_result.value_if();
        EXPECT_TRUE(std::ranges::equal(
            bytes,
            std::span{texels}.subspan(offsets.at(mip), offsets.at(mip + 1) - offsets.at(mip))));
    }

    EXPECT_EQ(error_of(resources.try_readback(atlas, 3)), resource_errc::invalid_mip);
    const auto scheduled_2 = resources.try_state(atlas);
    ASSERT_TRUE(scheduled_2.has_value());
    EXPECT_EQ(*scheduled_2.value_if(), resource_state::shader_read);
}

/// @brief Cancellation retires both atlas handles but keeps the queue's staging alive.
TEST_F(resource_test, retiring_mipped_atlas_preserves_allocation_and_descriptor_until_fence)
{
    gpu_gate gate{graphics};
    ASSERT_TRUE(gate.ready());
    const auto atlas_result =
        resources.try_create_texture({7, 3, texture_role::sampled, texture_format::r8_unorm, 3});
    ASSERT_TRUE(atlas_result.has_value());
    const auto atlas = *atlas_result.value_if();
    const auto view_result = resources.try_create_view(atlas);
    ASSERT_TRUE(view_result.has_value());
    const auto view = *view_result.value_if();
    const std::array<std::byte, 25> source{};
    const auto fence_result = resources.try_upload(atlas, source);
    ASSERT_TRUE(fence_result.has_value());
    const auto fence = *fence_result.value_if();
    ASSERT_TRUE(resources.try_release(atlas).has_value());
    ASSERT_TRUE(resources.try_release(view).has_value());
    ASSERT_TRUE(resources.try_collect().has_value());
    EXPECT_EQ(error_of(resources.try_create_view(atlas)), resource_errc::invalid_handle);
    const auto occupancy_2 = resources.try_statistics();
    ASSERT_TRUE(occupancy_2.has_value());
    EXPECT_EQ(occupancy_2.value_if()->retired_resources, 1U);
    const auto occupancy_3 = resources.try_statistics();
    ASSERT_TRUE(occupancy_3.has_value());
    EXPECT_EQ(occupancy_3.value_if()->retired_descriptors, 1U);
    const auto occupancy_4 = resources.try_statistics();
    ASSERT_TRUE(occupancy_4.has_value());
    EXPECT_GT(occupancy_4.value_if()->staging_bytes, source.size());
    gate.open();
    ASSERT_TRUE(resources.try_wait(fence).has_value());
    const auto occupancy_5 = resources.try_statistics();
    ASSERT_TRUE(occupancy_5.has_value());
    EXPECT_EQ(occupancy_5.value_if()->retired_resources, 0U);
    const auto occupancy_6 = resources.try_statistics();
    ASSERT_TRUE(occupancy_6.has_value());
    EXPECT_EQ(occupancy_6.value_if()->retired_descriptors, 0U);
    const auto occupancy_7 = resources.try_statistics();
    ASSERT_TRUE(occupancy_7.has_value());
    EXPECT_EQ(occupancy_7.value_if()->staging_bytes, 0U);
}

/// @brief Admission charges native padding, preserving the untouched texture on failure.
TEST_F(resource_test, rejects_mip_staging_that_exceeds_aligned_budget)
{
    const auto atlas_result =
        resources.try_create_texture({32, 32, texture_role::sampled, texture_format::r8_unorm, 2});
    ASSERT_TRUE(atlas_result.has_value());
    const auto atlas = *atlas_result.value_if();
    const std::array<std::byte, 1280> texels{};
    EXPECT_EQ(error_of(resources.try_upload(atlas, texels)), resource_errc::staging_budget);
    const auto scheduled_3 = resources.try_state(atlas);
    ASSERT_TRUE(scheduled_3.has_value());
    EXPECT_EQ(*scheduled_3.value_if(), resource_state::copy_destination);
    const auto initialized_3 = resources.try_ready(atlas);
    ASSERT_TRUE(initialized_3.has_value());
    EXPECT_FALSE(*initialized_3.value_if());
    const auto occupancy_8 = resources.try_statistics();
    ASSERT_TRUE(occupancy_8.has_value());
    EXPECT_EQ(occupancy_8.value_if()->pending_transfers, 0U);
    const auto occupancy_9 = resources.try_statistics();
    ASSERT_TRUE(occupancy_9.has_value());
    EXPECT_EQ(occupancy_9.value_if()->staging_bytes, 0U);
}

/// @brief A texture view exposes the uploaded tail through the existing custom shader ABI.
TEST_F(pass_test, custom_shader_samples_non_base_mip)
{
    triangle({1, 1, 1, 1});
    const auto atlas_result =
        resources.try_create_texture({3, 2, texture_role::sampled, texture_format::r8_unorm, 2});
    ASSERT_TRUE(atlas_result.has_value());
    const auto atlas = *atlas_result.value_if();
    std::array<std::byte, 7> texels{};
    texels.back() = std::byte{192};
    ASSERT_TRUE(resources.try_upload(atlas, texels).has_value());
    const auto view_result = resources.try_create_view(atlas);
    ASSERT_TRUE(view_result.has_value());
    const auto view = *view_result.value_if();
    pipeline_description description;
    description.program = shader_program::custom;
    description.source = R"(
        Texture2D<float4> atlas : register(t0);
        SamplerState clamp_sampler : register(s0);
        float4 vertex_main(float3 p : POSITION) : SV_Position { return float4(p, 1); }
        float4 pixel_main() : SV_Target {
            return float4(atlas.SampleLevel(clamp_sampler, float2(0.5, 0.5), 1).r, 0, 0, 1);
        })";
    const auto compiled_pipeline = renderer.try_create_pipeline(description);
    ASSERT_NE(compiled_pipeline.value_if(), nullptr);
    pipeline = *compiled_pipeline.value_if();
    auto draw = pass();
    draw.draws.front().texture = view;
    const std::array passes{draw};
    ASSERT_TRUE(renderer.try_submit(frame_plan{passes}).has_value());
    EXPECT_EQ(pixel(4, 4), (std::array<unsigned, 4>{192, 0, 0, 255}));
}
} // namespace atlas::renderer::tests
