/** @file @brief CPU jobs prepare aligned payloads before coordinator-owned GPU upload. */
#include <array>
#include <atlas/diagnostics/profiling.hpp>
#include <atlas/jobs/job_system.hpp>
#include <atlas/jobs_diagnostics/observer.hpp>
#include <atlas/memory/runtime_resource.hpp>
#include <atlas/renderer/passes.hpp>
#include <gtest/gtest.h>
#include <sstream>

namespace atlas::renderer::tests
{
/// @brief Keep adjacent CPU write regions on separate cache lines before texture upload.
struct alignas(64) pixel_row
{
    std::array<std::byte, 256> bytes{}; ///< Sixty-four tightly packed RGBA pixels.
};

static_assert(sizeof(pixel_row) == 256);

/// @brief Input ownership is retained by the root and every attached child.
struct pixel_work
{
    std::shared_ptr<std::pmr::memory_resource> memory; ///< Outlives the PMR row allocation.
    std::shared_ptr<std::pmr::vector<pixel_row>>
        rows; ///< Exclusive disjoint writes, then immutable source bytes.
};

/// @brief One independent group of whole aligned rows.
struct row_work
{
    pixel_work input;  ///< Shared immutable ownership metadata.
    std::size_t begin; ///< First exclusively written row.
    std::size_t count; ///< Number of rows in this child.
};

/// @brief The existing application pool prepares data; no worker enters the GPU API or waits on a
/// fence.
TEST(renderer_jobs_integration_tests, prepares_with_attached_jobs_and_uploads_on_coordinator)
{
    auto memory = memory::make_runtime_resource();
    auto profile = std::make_shared<diagnostics::profiler>();
    jobs::job_system_options options;
    options.worker_count = 2;
    options.scratch.upstream = memory.get();
    options.observer = jobs_diagnostics::make_observer({}, profile);
    jobs::job_system pool{options};
    pixel_work input{memory, std::make_shared<std::pmr::vector<pixel_row>>(memory.get())};
    input.rows->resize(8);
    auto prepared = pool.dispatcher().run(
        jobs::job_label{"prepare texture", "renderer.cpu"}, input,
        [](jobs::job_context& parent, pixel_work& state)
        {
            for (std::size_t begin = 0; begin < 8; begin += 4)
            {
                parent.spawn("prepare rows", row_work{state, begin, 4},
                             [](jobs::job_context& context, row_work& work)
                             {
                                 auto rows =
                                     std::span{*work.input.rows}.subspan(work.begin, work.count);
                                 auto writing = context.try_access(jobs::write_access(rows));
                                 ASSERT_TRUE(writing.has_value());
                                 for (std::size_t row = 0; row < rows.size(); ++row)
                                 {
                                     rows[row].bytes.fill(static_cast<std::byte>(work.begin + row));
                                 }
                             });
            }
        });
    ASSERT_TRUE(prepared.wait_result().has_value());
    device graphics{{adapter_preference::software}, memory, {{}, profile}};
    resource_store resources{graphics};
    const auto texture_result = resources.try_create_texture({64, 8});
    ASSERT_TRUE(texture_result.has_value());
    const auto texture = *texture_result.value_if();
    const auto bytes = std::as_bytes(std::span{*input.rows});
    const auto uploaded_result = resources.try_upload(texture, bytes);
    ASSERT_TRUE(uploaded_result.has_value());
    const auto uploaded = *uploaded_result.value_if();
    ASSERT_TRUE(resources.try_wait(uploaded).has_value());
    const auto result_result = resources.try_readback(texture);
    ASSERT_TRUE(result_result.has_value());
    const auto& result = *result_result.value_if();
    ASSERT_EQ(result.size(), 64U * 8U * 4U);
    EXPECT_TRUE(std::equal(result.begin(), result.end(), bytes.begin(), bytes.end()));
    const std::array<vertex, 3> vertices{{{{-1, -1, 0}, {1, 1, 1, 1}, {0.5F, 0.75F}},
                                          {{-1, 3, 0}, {1, 1, 1, 1}, {0.5F, 0.75F}},
                                          {{3, -1, 0}, {1, 1, 1, 1}, {0.5F, 0.75F}}}};
    const auto geometry_result = resources.try_create_buffer({sizeof(vertices)});
    ASSERT_TRUE(geometry_result.has_value());
    const auto geometry = *geometry_result.value_if();
    ASSERT_TRUE(resources.try_upload(geometry, std::as_bytes(std::span{vertices})).has_value());
    const auto output_result = resources.try_create_texture({16, 16, texture_role::color_target});
    ASSERT_TRUE(output_result.has_value());
    const auto output = *output_result.value_if();
    const auto view_result = resources.try_create_view(texture);
    ASSERT_TRUE(view_result.has_value());
    const auto view = *view_result.value_if();
    pass_renderer renderer{resources};
    pipeline_description description;
    description.program = shader_program::textured;
    description.linear_sampling = false;
    draw_packet draw;
    const auto compiled_pipeline = renderer.try_create_pipeline(description);
    ASSERT_NE(compiled_pipeline.value_if(), nullptr);
    draw.pipeline = *compiled_pipeline.value_if();
    draw.vertices = geometry;
    draw.vertex_count = 3;
    draw.texture = view;
    pass_description pass;
    pass.color.target = output;
    pass.draws.push_back(draw);
    const std::array passes{pass};
    const auto frame = frame_plan::try_create(passes);
    ASSERT_NE(frame.value_if(), nullptr);
    const auto submitted = renderer.try_submit(*frame.value_if());
    ASSERT_NE(submitted.value_if(), nullptr);
    ASSERT_TRUE(resources.try_wait(*submitted.value_if()).has_value());
    const auto rendered_result = resources.try_readback(output);
    ASSERT_TRUE(rendered_result.has_value());
    const auto& rendered = *rendered_result.value_if();
    EXPECT_TRUE(std::all_of(rendered.begin(), rendered.end(),
                            [](std::byte value)
                            {
                                return value == std::byte{6};
                            }));
    ASSERT_TRUE(resources.try_release(view).has_value());
    ASSERT_TRUE(resources.try_release(geometry).has_value());
    ASSERT_TRUE(resources.try_release(output).has_value());
    ASSERT_TRUE(resources.try_release(texture).has_value());
    ASSERT_TRUE(resources.try_collect().has_value());
    const auto occupancy = resources.try_statistics();
    ASSERT_TRUE(occupancy.has_value());
    EXPECT_EQ(occupancy.value_if()->allocation_bytes, 0U);
    pool.shutdown();
    const auto errors = graphics.try_debug_error_count();
    ASSERT_TRUE(errors.has_value());
    EXPECT_EQ(*errors.value_if(), 0U);
    std::ostringstream trace;
    EXPECT_TRUE(profile->write_chrome_trace(trace));
    EXPECT_EQ(trace.str().find("resource.upload") != std::string::npos,
              diagnostics::instrumentation_enabled);
}
} // namespace atlas::renderer::tests
