/** @file @brief Reference pixels and bounded native registration for authored material shaders. */
#include <algorithm>
#include <atlas/ui_renderer/paint_renderer.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_renderer::tests
{
namespace
{
constexpr std::string_view shape_source = R"(
cbuffer material : register(b1) { float4 a; float4 b; float4 c; float4 d; };
float4 atlas_material(float4 color, float2 uv) {
    return float4(color.r * a.x, color.g * d.x, 0, color.a);
}
)"; ///< Maps two stable slots to visibly distinct linear channels.

constexpr std::string_view sampled_source = R"(
cbuffer material : register(b1) { float4 region; };
Texture2D<float4> image : register(t0);
SamplerState clamp_sampler : register(s0);
float4 atlas_material(float4 color, float2 uv) {
    return image.Sample(clamp_sampler, uv * region.zw + region.xy) * color;
}
)"; ///< Matches the texture parameter ABI exactly.

constexpr std::string_view mismatched_source = R"(
cbuffer material : register(b1) { float4 a; };
float4 atlas_material(float4 color, float2 uv) { return a; }
)"; ///< Valid HLSL, incompatible with either strict material family.

/// @brief Build a full-screen quad with a caller-supplied inherited rectangular scissor.
ui::paint_quad quad(ui::layout_rect clip, std::array<float, 4> color)
{
    ui::paint_quad result;
    result.clip = clip;
    result.bounds = {0, 0, 16, 16};
    constexpr std::array<ui::layout_point, 6> corners{
        {{0, 0}, {1, 0}, {0, 1}, {0, 1}, {1, 0}, {1, 1}}};
    for (std::size_t index = 0; index < corners.size(); ++index)
    {
        const auto coord = corners.at(index);
        result.vertices.at(index) = {{16 * coord.x, 16 * coord.y}, coord, color};
    }

    return result;
}

/// @brief Use a tight pipeline limit to exercise rollback and retirement under pressure.
class authored_material_test : public testing::Test
{
  protected:
    renderer::device graphics{{renderer::adapter_preference::software}}; ///< Deterministic WARP.
    renderer::resource_store resources{graphics}; ///< Own resources through GPU completion.
    renderer::pass_renderer passes{resources, {.max_pipelines = 3}}; ///< Only one spare PSO.

    /// @brief Require the initial pair of material pipelines.
    void SetUp() override
    {
        const auto created_target =
            resources.try_create_texture({16, 16, renderer::texture_role::color_target});
        ASSERT_TRUE(created_target.has_value());
        target = *created_target.value_if();

        auto candidate = paint_renderer::create(resources, passes);
        ASSERT_NE(candidate.value_if(), nullptr);
        painter = std::move(*candidate.value_if());
    }

    std::unique_ptr<paint_renderer> painter; ///< Reusable material renderer.
    renderer::texture_handle target{};       ///< Reference output.

    /// @brief Only a complete submission may produce a GPU wait.
    bool wait(const paint_result<renderer::completion_token>& submitted)
    {
        return submitted.has_value() && resources.try_wait(*submitted.value_if()).has_value();
    }

    /// @brief Read one tight RGBA reference pixel.
    std::array<unsigned, 4> pixel(std::size_t x, std::size_t y)
    {
        const auto bytes_result = resources.try_readback(target);
        if (!bytes_result.has_value())
        {
            ADD_FAILURE() << "Pixel readback rejected";
            return {};
        }

        const auto& bytes = *bytes_result.value_if();
        const auto offset = (y * 16 + x) * 4;
        return {std::to_integer<unsigned>(bytes.at(offset)),
                std::to_integer<unsigned>(bytes.at(offset + 1)),
                std::to_integer<unsigned>(bytes.at(offset + 2)),
                std::to_integer<unsigned>(bytes.at(offset + 3))};
    }

    /// @brief Drain before inspecting native validation messages.
    void TearDown() override
    {
        ASSERT_TRUE(graphics.try_wait_idle().has_value());
        const auto errors = graphics.try_debug_error_count();
        ASSERT_TRUE(errors.has_value());
        EXPECT_EQ(*errors.value_if(), 0U);
    }
};
} // namespace

/// @brief Resolve named shader vector lanes to the same commands that supply draw constants.
TEST_F(authored_material_test, ReflectionMapsShaderNamesToAnimatedMaterialSlots)
{
    const auto reflected = reflect_material_parameters({1, ui::material_kind::shape, shape_source});
    ASSERT_NE(reflected.value_if(), nullptr);
    const auto& fields = *reflected.value_if();
    const auto radius =
        std::ranges::find(fields, ui::property::material_radius_tl, &material_parameter::slot);
    ASSERT_NE(radius, fields.end());
    EXPECT_EQ(radius->name, "a.x");
    const auto unite =
        std::ranges::find(fields, ui::property::material_union, &material_parameter::slot);
    ASSERT_NE(unite, fields.end());
    EXPECT_EQ(unite->name, "d.x");
}

/// @brief Use native GPU pixels to verify automatic registration and successive constant values.
TEST_F(authored_material_test, MaterialPacketCompilesStreamedShaderAndUpdatesGpuConstants)
{
    auto foreground = quad({0, 0, 16, 16}, {1, 1, 1, 1});
    foreground.material =
        ui::material_style{.kind = ui::material_kind::shape,
                           .radius = {1, 0, 0, 0},
                           .shader = 8,
                           .shader_source = std::make_shared<const std::string>(shape_source)};
    const paint_list packet{{0, 0, 16, 16}, std::span{&foreground, 1}};
    ASSERT_TRUE(wait(painter->submit_quads(packet, target, {16, 16})));
    EXPECT_EQ(pixel(4, 4).at(0), 255u);
    foreground.material->radius[0] = 0.25F;
    ASSERT_TRUE(wait(painter->submit_quads(packet, target, {16, 16})));
    EXPECT_NEAR(pixel(4, 4).at(0), 64, 1);
}

/// @brief Validate actual pixel reflection and preserve painter order, alpha and scissor.
TEST_F(authored_material_test, ShapeShaderKeepsClipBlendAndRetirement)
{
    constexpr auto shape = ui::material_kind::shape;
    const auto mismatch = painter->register_shader({1, shape, mismatched_source});
    ASSERT_NE(mismatch.error_if(), nullptr);
    EXPECT_EQ(*mismatch.error_if(), paint_errc::pipeline);
    ASSERT_TRUE(painter->register_shader({1, shape, shape_source}).has_value());
    const auto duplicate = painter->register_shader({1, shape, shape_source});
    ASSERT_NE(duplicate.error_if(), nullptr);
    EXPECT_EQ(*duplicate.error_if(), paint_errc::duplicate_key);
    const auto exhausted = painter->register_shader({2, shape, shape_source});
    ASSERT_NE(exhausted.error_if(), nullptr);
    EXPECT_EQ(*exhausted.error_if(), paint_errc::pipeline);
    auto foreground = quad({0, 0, 8, 16}, {1, 0, 0, 0.5F});
    foreground.material = ui::material_style{.kind = shape, .radius = {1, 0, 0, 0}, .shader = 1};
    const std::array ordered{quad({0, 0, 16, 16}, {0, 0, 1, 1}), foreground};
    const paint_list packet{{0, 0, 16, 16}, ordered};
    const auto submitted = painter->submit_quads(packet, target, {16, 16});
    ASSERT_TRUE(painter->release_shader(1).has_value());
    const auto stale = painter->submit_quads(packet, target, {16, 16});
    ASSERT_NE(stale.error_if(), nullptr);
    EXPECT_EQ(*stale.error_if(), paint_errc::shader);
    ASSERT_TRUE(wait(submitted));
    const auto blended = pixel(4, 4);
    EXPECT_NEAR(blended.at(0), 128, 1);
    EXPECT_NEAR(blended.at(2), 128, 1);
    EXPECT_EQ(pixel(12, 4), (std::array<unsigned, 4>{0, 0, 255, 255}));
    ASSERT_TRUE(painter->register_shader({2, shape, shape_source}).has_value());
}

/// @brief A custom sampled template uses the actual typed texture view and its lifetime checks.
TEST_F(authored_material_test, SampledShaderUsesSrgbViewAndRejectsRetiredDescriptor)
{
    constexpr auto kind = ui::material_kind::texture;
    const auto mismatch = painter->register_shader({1, kind, mismatched_source});
    ASSERT_NE(mismatch.error_if(), nullptr);
    EXPECT_EQ(*mismatch.error_if(), paint_errc::pipeline);
    ASSERT_TRUE(painter->register_shader({1, kind, sampled_source}).has_value());
    const auto image_result = resources.try_create_texture(
        {1, 1, renderer::texture_role::sampled, renderer::texture_format::rgba8_srgb});
    ASSERT_TRUE(image_result.has_value());
    const auto image = *image_result.value_if();
    const std::array source{std::byte{128}, std::byte{128}, std::byte{128}, std::byte{255}};
    ASSERT_TRUE(resources.try_upload(image, source).has_value());
    const auto view_result = resources.try_create_view(image);
    ASSERT_TRUE(view_result.has_value());
    const auto view = *view_result.value_if();
    auto material = quad({0, 0, 16, 16}, {1, 1, 1, 1});
    material.texture = 2;
    material.material = ui::material_style{.shader = 1};
    const std::array quads{material};
    const paint_list packet{{0, 0, 16, 16}, quads};
    const std::array bindings{texture_binding{2, view}};
    ASSERT_TRUE(wait(painter->submit_quads(packet, target, {16, 16}, bindings)));
    EXPECT_NEAR(pixel(4, 4).at(0), 55, 1);
    ASSERT_TRUE(resources.try_release(view).has_value());
    const auto retired = painter->submit_quads(packet, target, {16, 16}, bindings);
    ASSERT_NE(retired.error_if(), nullptr);
    EXPECT_EQ(*retired.error_if(), paint_errc::submission);
}
} // namespace atlas::ui_renderer::tests
