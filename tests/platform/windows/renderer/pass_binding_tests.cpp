/** @file @brief Root-layout transitions and reset batches preserve ordered pixels. */
#include "pass_test_support.hpp"
#include "submission_checks.hpp"

namespace atlas::renderer::tests
{
/// @brief Pixel readback validates root argument restoration on both fresh and reused lists.
TEST_F(pass_test, restores_arguments_after_root_layout_changes_and_completed_context_reuse)
{
    triangle({1, 1, 1, 1});
    pipeline_description custom;
    custom.program = shader_program::custom;
    custom.builtin_vertex = true;
    custom.pixel_parameters = true;
    custom.source = "cbuffer parameters:register(b1){float4 color;}; "
                    "float4 pixel_main():SV_Target{return color;}";
    const auto compiled_pipeline = renderer.try_create_pipeline(custom);
    ASSERT_NE(compiled_pipeline.value_if(), nullptr);
    const auto parameter_pipeline = *compiled_pipeline.value_if();
    for (unsigned iteration = 0; iteration < 4; ++iteration)
    {
        auto description = pass();
        auto colored = description.draws.front();
        colored.tint = {1, 0, 0, 1};
        auto parameterized = colored;
        parameterized.pipeline = parameter_pipeline;
        parameterized.pixel_parameters = {0, 0, 1, 1};
        parameterized.scissor = pixel_rectangle{8, 0, 16, 16};
        auto restored = colored;
        restored.scissor = pixel_rectangle{0, 0, 8, 16};
        description.draws = {colored, parameterized, restored};
        const std::array passes{description};
        ASSERT_TRUE(
            atlas::renderer::tests::completed(resources, renderer.try_submit(frame_plan{passes})));
        EXPECT_EQ(pixel(4, 8), (std::array<unsigned, 4>{255, 0, 0, 255}));
        EXPECT_EQ(pixel(12, 8), (std::array<unsigned, 4>{0, 0, 255, 255}));
        ASSERT_TRUE(renderer.try_collect().has_value());
    }
}
} // namespace atlas::renderer::tests
