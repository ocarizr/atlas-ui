/** @file @brief Application-created graphics coordination reuses a pool created on another thread.
 */
#include "../renderer/submission_checks.hpp"
#include <atlas/jobs/job_system.hpp>
#include <atlas/renderer/passes.hpp>
#include <atlas/renderer_jobs/executor.hpp>
#include <future>
#include <gtest/gtest.h>

namespace atlas::renderer_jobs::tests
{
/// @brief Graphics services stay on their creating coordinator while persistent workers record.
TEST(renderer_coordinator, application_owns_dedicated_thread_and_shared_pool)
{
    jobs::job_system pool{2};
    executor adapter{pool.dispatcher()};
    const auto main_thread = std::this_thread::get_id();
    auto result = std::async(
        std::launch::async,
        [&]
        {
            EXPECT_NE(std::this_thread::get_id(), main_thread);
            renderer::device graphics{{renderer::adapter_preference::software}};
            renderer::resource_store resources{graphics};
            renderer::pass_renderer rendering{resources};
            renderer::pass_description pass;
            const auto created_texture =
                resources.try_create_texture({8, 8, renderer::texture_role::color_target});
            ASSERT_TRUE(created_texture.has_value());
            pass.color.target = *created_texture.value_if();
            const std::array<renderer::vertex, 3> vertices{{{{-1, -1, 0}, {1, 1, 1, 1}, {}},
                                                            {{-1, 3, 0}, {1, 1, 1, 1}, {}},
                                                            {{3, -1, 0}, {1, 1, 1, 1}, {}}}};
            const auto geometry_result = resources.try_create_buffer({sizeof(vertices)});
            ASSERT_TRUE(geometry_result.has_value());
            const auto geometry = *geometry_result.value_if();
            ASSERT_TRUE(
                resources.try_upload(geometry, std::as_bytes(std::span{vertices})).has_value());
            renderer::draw_packet draw;
            const auto compiled_pipeline = rendering.try_create_pipeline({});
            ASSERT_NE(compiled_pipeline.value_if(), nullptr);
            draw.pipeline = *compiled_pipeline.value_if();
            draw.vertices = geometry;
            draw.vertex_count = 3;
            pass.draws.assign(2, draw);
            const std::array passes{pass};
            ASSERT_TRUE(atlas::renderer::tests::completed(
                resources,
                rendering.try_submit(renderer::frame_plan{passes}, adapter, {1, 2, true})));
            const auto recorded = rendering.try_last_recording();
            ASSERT_TRUE(recorded.has_value());
            EXPECT_EQ(recorded.value_if()->worker_batches, 2U);
            const auto readback = resources.try_readback(pass.color.target);
            ASSERT_TRUE(readback.has_value());
            EXPECT_EQ(readback.value_if()->size(), std::size_t{8} * 8 * 4);
            const auto errors = graphics.try_debug_error_count();
            ASSERT_TRUE(errors.has_value());
            EXPECT_EQ(*errors.value_if(), 0U);
        });
    result.get();
    EXPECT_EQ(pool.statistics().workers, 2U);
}
} // namespace atlas::renderer_jobs::tests
