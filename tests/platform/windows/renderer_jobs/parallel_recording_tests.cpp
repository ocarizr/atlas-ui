/** @file @brief Parallel D3D12 recording preserves sequential pixels, ownership and failure
 * atomicity. */
#include "../renderer/submission_checks.hpp"
#include "resource_test_support.hpp"
#include <atlas/jobs/job_system.hpp>
#include <atlas/renderer/passes.hpp>
#include <atlas/renderer_jobs/executor.hpp>
#include <functional>
#include <sstream>

namespace atlas::renderer_jobs::tests
{
/// @brief Synchronously complete one accepted task and omit the rest for contract validation.
class incomplete_executor final : public renderer::recording_executor
{
  public:
    renderer::recording_result execute(std::span<renderer::recording_task* const> tasks) override
    {
        return tasks.front()->try_run();
    } ///< Returns with omitted work but no outstanding threads.
};

/// @brief Intentionally record in reverse CPU order while joining every operation.
class reverse_executor final : public renderer::recording_executor
{
  public:
    renderer::recording_result execute(std::span<renderer::recording_task* const> tasks) override
    {
        for (auto iterator = tasks.rbegin(); iterator != tasks.rend(); ++iterator)
        {
            auto result = (*iterator)->try_run();
            if (!result.has_value())
            {
                return result;
            }
        }

        return renderer::recording_result::success();
    } ///< The GPU must still receive original frame order.
};

/// @brief Simulate coordinator callbacks pumped during an executor's joined wait.
class callback_executor final : public renderer::recording_executor
{
  public:
    std::function<void()> callback; ///< Coordinator callback before accepted work is joined.

    renderer::recording_result execute(std::span<renderer::recording_task* const> tasks) override
    {
        callback();
        for (auto* task : tasks)
        {
            auto result = task->try_run();
            if (!result.has_value())
            {
                return result;
            }
        }

        return renderer::recording_result::success();
    } ///< No tasks escape this synchronous scope.
};

/// @brief One application pool and one GPU coordinator per case.
class parallel_recording_test : public ::testing::Test
{
  protected:
    jobs::job_system pool{2};            ///< Existing application-owned workers.
    executor adapter{pool.dispatcher()}; ///< Non-owning bridge.
    std::shared_ptr<diagnostics::profiler> profile =
        std::make_shared<diagnostics::profiler>(); ///< Bounded inherited worker capture.
    renderer::device graphics{{renderer::adapter_preference::software},
                              {},
                              {{}, profile}};     ///< WARP validation with optional worker capture.
    renderer::resource_store resources{graphics}; ///< Fence-protected resources.
    renderer::pass_renderer renderer{resources};  ///< Single coordinator executor.
    renderer::texture_handle target{};            ///< Output image.

    /// @brief Allocate a color target before the test body can use the fixture.
    void SetUp() override
    {
        const auto created_target =
            resources.try_create_texture({16, 16, renderer::texture_role::color_target});
        ASSERT_TRUE(created_target.has_value());
        target = *created_target.value_if();
    }

    /// @brief Build an order-sensitive overdraw workload over one pass.
    renderer::pass_description description()
    {
        const std::array<renderer::vertex, 3> vertices{{{{-1, -1, 0}, {1, 1, 1, 1}, {}},
                                                        {{-1, 3, 0}, {1, 1, 1, 1}, {}},
                                                        {{3, -1, 0}, {1, 1, 1, 1}, {}}}};
        const auto geometry_result = resources.try_create_buffer({sizeof(vertices)});
        if (!geometry_result.has_value())
        {
            ADD_FAILURE() << "Vertex buffer creation failed";
            return {};
        }

        const auto geometry = *geometry_result.value_if();
        if (!resources.try_upload(geometry, std::as_bytes(std::span{vertices})).has_value())
        {
            ADD_FAILURE() << "Geometry upload failed";
            return {};
        }

        renderer::pipeline_description pipeline;
        pipeline.blend = renderer::blend_mode::straight_alpha;
        const auto compiled_pipeline = renderer.try_create_pipeline(pipeline);
        if (!compiled_pipeline.has_value())
        {
            ADD_FAILURE() << "pipeline creation failed";
            return {};
        }

        const auto state = *compiled_pipeline.value_if();
        renderer::pass_description pass;
        pass.color.target = target;
        for (unsigned index = 0; index < 32; ++index)
        {
            renderer::draw_packet draw;
            draw.pipeline = state;
            draw.vertices = geometry;
            draw.vertex_count = 3;
            draw.tint = index % 2 == 0 ? std::array<float, 4>{1, 0, 0, 0.2F}
                                       : std::array<float, 4>{0, 0, 1, 0.2F};
            pass.draws.push_back(draw);
        }

        return pass;
    }

    void TearDown() override
    {
        ASSERT_TRUE(graphics.try_wait_idle().has_value());
        const auto errors = graphics.try_debug_error_count();
        ASSERT_TRUE(errors.has_value());
        EXPECT_EQ(*errors.value_if(), 0U);
    } ///< Inspect validation after completion.
};

/// @brief Stable submission preserves blending order even when one pass spans several workers.
TEST_F(parallel_recording_test, matches_sequential_pixels_and_reuses_completed_contexts)
{
    const std::array passes{description()};
    const renderer::frame_plan frame{passes};
    const auto single = renderer.try_submit(frame);
    ASSERT_NE(single.value_if(), nullptr);
    ASSERT_TRUE(resources.try_wait(*single.value_if()).has_value());
    const auto reference_result = resources.try_readback(target);
    ASSERT_TRUE(reference_result.has_value());
    const auto& reference = *reference_result.value_if();
    for (unsigned iteration = 0; iteration < 4; ++iteration)
    {
        const auto parallel = renderer.try_submit(frame, adapter, {4, 4, true});
        ASSERT_NE(parallel.value_if(), nullptr);
        ASSERT_TRUE(resources.try_wait(*parallel.value_if()).has_value());
        const auto recorded = renderer.try_last_recording();
        ASSERT_TRUE(recorded.has_value());
        EXPECT_EQ(recorded.value_if()->command_lists, 4U);
        const auto recorded_2 = renderer.try_last_recording();
        ASSERT_TRUE(recorded_2.has_value());
        EXPECT_EQ(recorded_2.value_if()->worker_batches, 4U);
        const auto readback = resources.try_readback(target);
        ASSERT_TRUE(readback.has_value());
        EXPECT_EQ(*readback.value_if(), reference);
    }

    std::ostringstream trace;
    EXPECT_TRUE(profile->write_chrome_trace(trace));
    EXPECT_EQ(trace.str().find("renderer.record.batch") != std::string::npos,
              diagnostics::instrumentation_enabled);
    EXPECT_EQ(trace.str().find("renderer.record.join") != std::string::npos,
              diagnostics::instrumentation_enabled);
    EXPECT_EQ(profile->statistics().errors, 0U);
}

/// @brief Failed reflection and stale release do not disturb submitted resources.
TEST_F(parallel_recording_test, checked_registry_rejects_invalid_and_retired_handles)
{
    ASSERT_TRUE(renderer.try_access().has_value());
    const auto invalid = renderer::pass_renderer::try_create(resources, {0});
    ASSERT_NE(invalid.error_if(), nullptr);
    EXPECT_EQ(*invalid.error_if(), renderer::resource_errc::invalid_description);
    auto admitted = renderer::pass_renderer::try_create(resources);
    ASSERT_NE(admitted.value_if(), nullptr);
    EXPECT_TRUE((*admitted.value_if())->try_access().has_value());
    const auto reflected = renderer::try_reflect_pixel_constants({});
    ASSERT_NE(reflected.error_if(), nullptr);
    EXPECT_EQ(*reflected.error_if(), renderer::resource_errc::invalid_description);
    const auto pass = description();
    const auto& draw = pass.draws.front();
    const auto fence = renderer.try_submit(renderer::frame_plan{std::array{pass}});
    ASSERT_NE(fence.value_if(), nullptr);
    const auto foreign = resources.try_release(draw.vertices, {0, 42});
    ASSERT_NE(foreign.error_if(), nullptr);
    EXPECT_EQ(*foreign.error_if(), renderer::resource_errc::invalid_token);
    EXPECT_TRUE(resources.try_release(draw.vertices, *fence.value_if()).has_value());
    EXPECT_TRUE(renderer.try_release(draw.pipeline).has_value());
    const auto stale = renderer.try_release(draw.pipeline);
    ASSERT_NE(stale.error_if(), nullptr);
    EXPECT_EQ(*stale.error_if(), renderer::resource_errc::invalid_handle);
    const auto freed = resources.try_release(draw.vertices);
    ASSERT_NE(freed.error_if(), nullptr);
    EXPECT_EQ(*freed.error_if(), renderer::resource_errc::invalid_handle);
    EXPECT_TRUE(resources.try_wait(*fence.value_if()).has_value());
    EXPECT_TRUE(renderer.try_collect().has_value());
}

/// @brief Joined recording pins its input even when a coordinator callback replaces the caller's
/// owner.
TEST_F(parallel_recording_test, retains_snapshot_during_caller_replacement)
{
    auto pass = description();
    renderer::frame_plan frame{std::array{pass}};
    ASSERT_TRUE(atlas::renderer::tests::completed(resources, renderer.try_submit(frame)));
    const auto reference_result = resources.try_readback(target);
    ASSERT_TRUE(reference_result.has_value());
    const auto& reference = *reference_result.value_if();
    for (auto& draw : pass.draws)
    {
        draw.tint = {0, 1, 0, 1};
    }

    const renderer::frame_plan replacement{std::array{pass}};
    callback_executor callbacks;
    callbacks.callback = [&]
    {
        frame = replacement;
    };
    ASSERT_TRUE(atlas::renderer::tests::completed(
        resources, renderer.try_submit(frame, callbacks, {1, 4, true})));
    const auto recorded_3 = renderer.try_last_recording();
    ASSERT_TRUE(recorded_3.has_value());
    EXPECT_EQ(recorded_3.value_if()->worker_batches, 4U);
    const auto readback_2 = resources.try_readback(target);
    ASSERT_TRUE(readback_2.has_value());
    EXPECT_EQ(*readback_2.value_if(), reference);
    ASSERT_TRUE(atlas::renderer::tests::completed(resources, renderer.try_submit(frame)));
    const auto readback_3 = resources.try_readback(target);
    ASSERT_TRUE(readback_3.has_value());
    EXPECT_NE(*readback_3.value_if(), reference);
}

/// @brief Small frames bypass scheduler admission entirely, even if its pool has shut down.
TEST_F(parallel_recording_test, keeps_small_work_on_coordinator)
{
    const std::array passes{description()};
    pool.shutdown();
    ASSERT_TRUE(atlas::renderer::tests::completed(
        resources, renderer.try_submit(renderer::frame_plan{passes}, adapter)));
    const auto recorded_4 = renderer.try_last_recording();
    ASSERT_TRUE(recorded_4.has_value());
    EXPECT_EQ(recorded_4.value_if()->worker_batches, 0U);
}

/// @brief Software rasterization keeps its CPU budget unless parallel recording is explicitly
/// requested.
TEST_F(parallel_recording_test, software_backend_defaults_to_sequential_recording)
{
    const std::array passes{description()};
    pool.shutdown();
    ASSERT_TRUE(atlas::renderer::tests::completed(
        resources, renderer.try_submit(renderer::frame_plan{passes}, adapter, {1, 4})));
    const auto recorded_5 = renderer.try_last_recording();
    ASSERT_TRUE(recorded_5.has_value());
    EXPECT_EQ(recorded_5.value_if()->worker_batches, 0U);
}

/// @brief Pumped coordinator callbacks cannot invalidate the resolved resource transaction.
TEST_F(parallel_recording_test, rejects_reentrant_store_access_during_recording)
{
    const std::array passes{description()};
    callback_executor callbacks;
    callbacks.callback = [&]
    {
        const auto state = resources.try_state(target);
        ASSERT_NE(state.error_if(), nullptr);
        EXPECT_EQ(*state.error_if(), renderer::resource_errc::recording);
        const auto release = resources.try_release(target);
        ASSERT_NE(release.error_if(), nullptr);
        EXPECT_EQ(*release.error_if(), renderer::resource_errc::recording);
        const auto collect = resources.try_collect();
        ASSERT_NE(collect.error_if(), nullptr);
        EXPECT_EQ(*collect.error_if(), renderer::resource_errc::recording);
        const auto access = renderer.try_access();
        ASSERT_NE(access.error_if(), nullptr);
        EXPECT_EQ(*access.error_if(), renderer::resource_errc::recording);
        const auto create_pipeline = renderer.try_create_pipeline({});
        ASSERT_NE(create_pipeline.error_if(), nullptr);
        EXPECT_EQ(*create_pipeline.error_if(), renderer::resource_errc::recording);
    };
    ASSERT_TRUE(atlas::renderer::tests::completed(
        resources, renderer.try_submit(renderer::frame_plan{passes}, callbacks, {1, 4, true})));
    const auto initialized = resources.try_ready(target);
    ASSERT_TRUE(initialized.has_value());
    EXPECT_TRUE(*initialized.value_if());
}

/// @brief CPU completion order never changes GPU blending order.
TEST_F(parallel_recording_test, reverse_recording_order_matches_sequential_submission)
{
    const std::array passes{description()};
    const renderer::frame_plan frame{passes};
    ASSERT_TRUE(atlas::renderer::tests::completed(resources, renderer.try_submit(frame)));
    const auto reference_result = resources.try_readback(target);
    ASSERT_TRUE(reference_result.has_value());
    const auto& reference = *reference_result.value_if();
    reverse_executor reversed;
    ASSERT_TRUE(atlas::renderer::tests::completed(
        resources, renderer.try_submit(frame, reversed, {1, 4, true})));
    const auto readback_4 = resources.try_readback(target);
    ASSERT_TRUE(readback_4.has_value());
    EXPECT_EQ(*readback_4.value_if(), reference);
}

/// @brief Missing or cancelled batches cannot publish GPU commands, even after earlier CPU
/// recording.
TEST_F(parallel_recording_test, rejects_incomplete_and_cancelled_recording_before_gpu_execution)
{
    const std::array passes{description()};
    const renderer::frame_plan frame{passes};
    const auto native = std::static_pointer_cast<renderer::detail::native_device>(
        renderer::detail::device_access::try_retain(graphics));
    const auto before = native->next_fence;
    incomplete_executor incomplete;
    const auto omitted = renderer.try_submit(frame, incomplete, {1, 4, true});
    ASSERT_NE(omitted.error_if(), nullptr);
    EXPECT_EQ(*omitted.error_if(), renderer::recording_errc::incomplete);
    std::stop_source stop;
    stop.request_stop();
    executor cancelled{pool.dispatcher().with_options({.cancellation = stop.get_token()})};
    const auto execution = renderer.try_submit(frame, cancelled, {1, 4, true});
    ASSERT_NE(execution.error_if(), nullptr);
    EXPECT_EQ(*execution.error_if(), renderer::recording_errc::cancelled);
    EXPECT_EQ(native->next_fence, before);
    const auto initialized_2 = resources.try_ready(target);
    ASSERT_TRUE(initialized_2.has_value());
    EXPECT_FALSE(*initialized_2.value_if());
    const auto recorded_6 = renderer.try_last_recording();
    ASSERT_TRUE(recorded_6.has_value());
    EXPECT_EQ(recorded_6.value_if()->command_lists, 0U);
    ASSERT_TRUE(atlas::renderer::tests::completed(
        resources, renderer.try_submit(frame, adapter, {1, 4, true})));
}

/// @brief Texture dependencies crossing recording batches preserve barriers and pass operations.
TEST_F(parallel_recording_test, samples_prior_pass_output_across_batch_boundaries)
{
    auto first = description();
    auto second = first;
    const auto created_texture =
        resources.try_create_texture({16, 16, renderer::texture_role::color_target});
    ASSERT_TRUE(created_texture.has_value());
    second.color.target = *created_texture.value_if();
    second.draws.resize(16);
    renderer::pipeline_description textured;
    textured.program = renderer::shader_program::textured;
    const auto compiled_pipeline = renderer.try_create_pipeline(textured);
    ASSERT_NE(compiled_pipeline.value_if(), nullptr);
    const auto state = *compiled_pipeline.value_if();
    const auto view_result = resources.try_create_view(target);
    ASSERT_TRUE(view_result.has_value());
    const auto view = *view_result.value_if();
    for (auto& draw : second.draws)
    {
        draw.pipeline = state;
        draw.texture = view;
        draw.tint = {1, 1, 1, 1};
    }

    const std::array passes{first, second};
    const renderer::frame_plan frame{passes};
    ASSERT_TRUE(atlas::renderer::tests::completed(resources, renderer.try_submit(frame)));
    const auto reference_result = resources.try_readback(second.color.target);
    ASSERT_TRUE(reference_result.has_value());
    const auto& reference = *reference_result.value_if();
    ASSERT_TRUE(atlas::renderer::tests::completed(
        resources, renderer.try_submit(frame, adapter, {1, 4, true})));
    const auto readback_5 = resources.try_readback(second.color.target);
    ASSERT_TRUE(readback_5.has_value());
    EXPECT_EQ(*readback_5.value_if(), reference);
}

/// @brief A stopped scheduler cannot partially submit or initialize the frame.
TEST_F(parallel_recording_test, failure_before_join_preserves_gpu_and_resource_state)
{
    const std::array passes{description()};
    pool.shutdown();
    const auto native = std::static_pointer_cast<renderer::detail::native_device>(
        renderer::detail::device_access::try_retain(graphics));
    const auto before = native->next_fence;
    const auto execution = renderer.try_submit(renderer::frame_plan{passes}, adapter, {1, 4, true});
    ASSERT_NE(execution.error_if(), nullptr);
    EXPECT_EQ(*execution.error_if(), renderer::recording_errc::stopped);
    EXPECT_EQ(native->next_fence, before);
    const auto initialized_3 = resources.try_ready(target);
    ASSERT_TRUE(initialized_3.has_value());
    EXPECT_FALSE(*initialized_3.value_if());
    const auto scheduled = resources.try_state(target);
    ASSERT_TRUE(scheduled.has_value());
    EXPECT_EQ(*scheduled.value_if(), renderer::resource_state::copy_destination);
    const auto timing = renderer.try_gpu_timing();
    ASSERT_TRUE(timing.has_value());
    EXPECT_EQ(timing.value_if()->cancelled_frames, diagnostics::instrumentation_enabled ? 1U : 0U);
    const auto timing_2 = renderer.try_gpu_timing();
    ASSERT_TRUE(timing_2.has_value());
    EXPECT_EQ(timing_2.value_if()->completed_frames, 0U);
    const auto timing_3 = renderer.try_gpu_timing();
    ASSERT_TRUE(timing_3.has_value());
    EXPECT_EQ(timing_3.value_if()->dropped_intervals,
              diagnostics::instrumentation_enabled ? 2U : 0U);
    std::ostringstream rejected;
    EXPECT_TRUE(profile->write_chrome_trace(rejected));
    EXPECT_EQ(rejected.str().find("renderer.queue.submit"), std::string::npos);
    EXPECT_EQ(rejected.str().find("renderer.gpu.frame"), std::string::npos);
    ASSERT_TRUE(atlas::renderer::tests::completed(
        resources, renderer.try_submit(renderer::frame_plan{passes})));
}

/// @brief Every context remains retained behind the frame fence until explicit GPU release.
TEST_F(parallel_recording_test, protects_all_recording_contexts_while_frame_is_in_flight)
{
    renderer::pass_renderer bounded{resources, {4, 4, 128, 1, 4}};
    auto pass = description();
    renderer::pipeline_description pipeline;
    pipeline.blend = renderer::blend_mode::straight_alpha;
    const auto replacement_pipeline = bounded.try_create_pipeline(pipeline);
    ASSERT_NE(replacement_pipeline.value_if(), nullptr);
    const auto state = *replacement_pipeline.value_if();
    for (auto& draw : pass.draws)
    {
        draw.pipeline = state;
    }

    const std::array passes{pass};
    renderer::tests::gpu_gate gate{graphics};
    ASSERT_TRUE(gate.ready());
    const auto done = bounded.try_submit(renderer::frame_plan{passes}, adapter, {1, 4, true});
    ASSERT_NE(done.value_if(), nullptr);
    const auto execution = bounded.try_submit(renderer::frame_plan{passes}, adapter, {1, 4, true});
    ASSERT_NE(execution.error_if(), nullptr);
    EXPECT_EQ(*execution.error_if(), renderer::recording_errc::capacity_exceeded);
    gate.open();
    ASSERT_TRUE(resources.try_wait(*done.value_if()).has_value());
    ASSERT_TRUE(atlas::renderer::tests::completed(
        resources, bounded.try_submit(renderer::frame_plan{passes}, adapter, {1, 4, true})));
}
} // namespace atlas::renderer_jobs::tests
