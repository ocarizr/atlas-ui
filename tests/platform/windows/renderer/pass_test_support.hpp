/** @file @brief Isolated generic pass fixtures and pixel readback helpers. */
#pragma once
#include "resource_test_support.hpp"
#include <atlas/renderer/passes.hpp>
#include <atlas/window/window.hpp>
#include <cstring>

namespace atlas::renderer::tests
{
/// @brief Each case owns independent resources and checks debug errors when validation is active.
class pass_test : public ::testing::Test
{
  protected:
    device graphics{{adapter_preference::software}}; ///< Deterministic software device.
    resource_store resources{graphics};              ///< Shared registry.
    pass_renderer renderer{resources};               ///< Generic pass submission.
    texture_handle target{};                         ///< Offscreen output.

    /// @brief Allocate a color target before the test body can use the fixture.
    void SetUp() override
    {
        const auto created_target =
            resources.try_create_texture({16, 16, texture_role::color_target});
        ASSERT_TRUE(created_target.has_value());
        target = *created_target.value_if();
    }

    buffer_handle geometry{};   ///< Optional full-screen triangle.
    pipeline_handle pipeline{}; ///< Default colored state.

    /// @brief Upload a large triangle covering the attachment.
    void triangle(std::array<float, 4> color = {1, 0, 0, 1}, float z = 0.5F)
    {
        const std::array<vertex, 3> vertices{
            {{{-1, -1, z}, color, {}}, {{-1, 3, z}, color, {}}, {{3, -1, z}, color, {}}}};
        const auto created_buffer = resources.try_create_buffer({sizeof(vertices)});
        ASSERT_TRUE(created_buffer.has_value());
        geometry = *created_buffer.value_if();
        ASSERT_TRUE(resources.try_upload(geometry, std::as_bytes(std::span{vertices})).has_value());
        const auto compiled_pipeline = renderer.try_create_pipeline({});
        ASSERT_NE(compiled_pipeline.value_if(), nullptr);
        pipeline = *compiled_pipeline.value_if();
    }

    /// @brief Build one ordered draw or a clear-only pass.
    pass_description pass() const
    {
        pass_description result;
        result.color.target = target;
        if (geometry.owner != 0)
        {
            draw_packet draw;
            draw.pipeline = pipeline;
            draw.vertices = geometry;
            draw.vertex_count = 3;
            result.draws.push_back(draw);
        }

        return result;
    }

    /// @brief Read one tight RGBA pixel after queue completion.
    std::array<unsigned, 4> pixel(std::uint32_t x, std::uint32_t y)
    {
        const auto bytes_result = resources.try_readback(target);
        if (!bytes_result.has_value())
        {
            ADD_FAILURE() << "Pixel readback rejected";
            return {};
        }

        const auto& bytes = *bytes_result.value_if();
        const auto offset = (static_cast<std::size_t>(y) * 16 + x) * 4;
        return {std::to_integer<unsigned>(bytes[offset]),
                std::to_integer<unsigned>(bytes[offset + 1]),
                std::to_integer<unsigned>(bytes[offset + 2]),
                std::to_integer<unsigned>(bytes[offset + 3])};
    }

    /// @brief Drain before examining validation errors.
    void TearDown() override
    {
        ASSERT_TRUE(graphics.try_wait_idle().has_value());
        const auto errors = graphics.try_debug_error_count();
        ASSERT_TRUE(errors.has_value());
        EXPECT_EQ(*errors.value_if(), 0U);
    }
};

} // namespace atlas::renderer::tests
