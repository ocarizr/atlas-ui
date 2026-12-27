/** @file @brief GPU queries are consumed only after fences and obey optional capture compilation.
 */
#include "gpu_clock.hpp"
#include "resource_test_support.hpp"
#include "submission_checks.hpp"
#include <atlas/renderer/passes.hpp>
#include <sstream>

namespace atlas::renderer::tests
{
/// @brief Large absolute tick values are subtracted before conversion and aligned to steady time.
TEST(gpu_clock, maps_bracketed_ticks_and_rejects_drift)
{
    using namespace std::chrono_literals;
    const auto now = diagnostics::profiler::clock::now();
    const detail::gpu_clock_sample first{UINT64_MAX - 10000, now, 1us};
    auto last = first;
    last.gpu += 1000;
    last.cpu += 1ms;
    const auto mapped =
        detail::correlate_gpu(first, last, 1000000, first.gpu + 100, first.gpu + 900);
    if (!mapped)
    {
        FAIL() << "Expected a calibrated GPU interval";
    }

    EXPECT_EQ(mapped->first, now + 100us);
    EXPECT_EQ(mapped->second, now + 900us);
    last.cpu += 10ms;
    EXPECT_FALSE(detail::correlate_gpu(first, last, 1000000, first.gpu, last.gpu));
}

/// @brief Invalid frequencies, reversals, stale anchors and imprecise CPU bridges are discarded.
TEST(gpu_clock, rejects_untrustworthy_intervals)
{
    using namespace std::chrono_literals;
    const auto now = diagnostics::profiler::clock::now();
    const detail::gpu_clock_sample first{100, now, 1us};
    const detail::gpu_clock_sample last{1100, now + 1ms, 1us};
    EXPECT_FALSE(detail::correlate_gpu(first, last, 0, 200, 900));
    EXPECT_FALSE(detail::correlate_gpu(first, last, 1000000, 900, 200));
    EXPECT_FALSE(detail::correlate_gpu(first, last, 1000000, 99, 900));
    EXPECT_FALSE(detail::correlate_gpu(first, last, 1000000, 200, 1101));
    EXPECT_FALSE(detail::correlate_gpu(last, first, 1000000, 200, 900));
    EXPECT_FALSE(detail::correlate_gpu({100, now, 2ms}, last, 1000000, 200, 900));
    EXPECT_FALSE(detail::correlate_gpu(first, {100000100, now + 100s, 1us}, 1000000, 200, 900));
}

/// @brief A CPU join never makes pending GPU timestamp/readback data available.
TEST(gpu_timing, publishes_fenced_duration_only_with_capture_enabled)
{
    auto capture = std::make_shared<diagnostics::profiler>();
    device graphics{{adapter_preference::software}, {}, {{}, capture}};
    resource_store resources{graphics};
    pass_renderer passes{resources};
    pass_description description;
    const auto created_texture = resources.try_create_texture({8, 8, texture_role::color_target});
    ASSERT_TRUE(created_texture.has_value());
    description.color.target = *created_texture.value_if();
    const std::array plan{description};
    gpu_gate gate{graphics};
    ASSERT_TRUE(gate.ready());
    const auto done = passes.try_submit(frame_plan{plan});
    ASSERT_NE(done.value_if(), nullptr);
    ASSERT_TRUE(passes.try_collect().has_value());
    const auto timing = passes.try_gpu_timing();
    ASSERT_TRUE(timing.has_value());
    EXPECT_EQ(timing.value_if()->completed_frames, 0U);
    gate.open();
    ASSERT_TRUE(resources.try_wait(*done.value_if()).has_value());
    ASSERT_TRUE(passes.try_collect().has_value());
    const auto timing_2 = passes.try_gpu_timing();
    ASSERT_TRUE(timing_2.has_value());
    EXPECT_EQ(timing_2.value_if()->completed_frames,
              diagnostics::instrumentation_enabled ? 1U : 0U);
    const auto timing_3 = passes.try_gpu_timing();
    ASSERT_TRUE(timing_3.has_value());
    EXPECT_GE(timing_3.value_if()->last_duration_us, 0);
    std::ostringstream trace;
    EXPECT_TRUE(capture->write_chrome_trace(trace));
    EXPECT_EQ(trace.str().find("renderer.gpu.duration_us") != std::string::npos,
              diagnostics::instrumentation_enabled);
    EXPECT_EQ(trace.str().find("renderer.gpu.pass") != std::string::npos,
              diagnostics::instrumentation_enabled);
    EXPECT_EQ(trace.str().find("renderer.queue.submit") != std::string::npos,
              diagnostics::instrumentation_enabled);
    EXPECT_EQ(capture->statistics().errors, 0U);
    const auto errors = graphics.try_debug_error_count();
    ASSERT_TRUE(errors.has_value());
    EXPECT_EQ(*errors.value_if(), 0U);
}

/// @brief Saturating the optional query pool never rejects or truncates the rendered frame.
TEST(gpu_timing, bounds_queries_and_accounts_for_unmeasured_passes)
{
    auto capture = std::make_shared<diagnostics::profiler>();
    device graphics{{adapter_preference::software}, {}, {{}, capture}};
    resource_store resources{graphics};
    pass_renderer passes{resources, {4, 65, 128, 1, 4}};
    pass_description description;
    const auto created_texture_2 = resources.try_create_texture({8, 8, texture_role::color_target});
    ASSERT_TRUE(created_texture_2.has_value());
    description.color.target = *created_texture_2.value_if();
    std::vector<pass_description> plan(65, description);
    plan.back().color.clear_color = {1, 0, 0, 1};
    const auto snapshot = frame_plan::try_create(plan);
    ASSERT_TRUE(snapshot.has_value());
    ASSERT_TRUE(
        atlas::renderer::tests::completed(resources, passes.try_submit(*snapshot.value_if())));
    ASSERT_TRUE(passes.try_collect().has_value());
    const auto stats_result = passes.try_gpu_timing();
    ASSERT_TRUE(stats_result.has_value());
    const auto stats = *stats_result.value_if();
    EXPECT_EQ(stats.completed_frames, diagnostics::instrumentation_enabled ? 1U : 0U);
    EXPECT_EQ(stats.completed_passes, diagnostics::instrumentation_enabled ? 64U : 0U);
    EXPECT_EQ(stats.dropped_intervals, diagnostics::instrumentation_enabled ? 1U : 0U);
    EXPECT_EQ(stats.calibration_failures, 0U);
    const auto errors_2 = graphics.try_debug_error_count();
    ASSERT_TRUE(errors_2.has_value());
    EXPECT_EQ(*errors_2.value_if(), 0U);
    const auto pixels_result = resources.try_readback(description.color.target);
    ASSERT_TRUE(pixels_result.has_value());
    const auto& pixels = *pixels_result.value_if();
    ASSERT_EQ(pixels.size(), 8U * 8U * 4U);
    EXPECT_EQ(pixels[0], std::byte{255});
    EXPECT_EQ(pixels[1], std::byte{0});
    ASSERT_TRUE(passes.try_collect().has_value());
    const auto timing_4 = passes.try_gpu_timing();
    ASSERT_TRUE(timing_4.has_value());
    EXPECT_EQ(timing_4.value_if()->completed_passes, stats.completed_passes);
    ASSERT_TRUE(atlas::renderer::tests::completed(
        resources, passes.try_submit(frame_plan{std::array{description}})));
    ASSERT_TRUE(passes.try_collect().has_value());
    const auto timing_5 = passes.try_gpu_timing();
    ASSERT_TRUE(timing_5.has_value());
    EXPECT_EQ(timing_5.value_if()->completed_passes,
              diagnostics::instrumentation_enabled ? 65U : 0U);
    const auto timing_6 = passes.try_gpu_timing();
    ASSERT_TRUE(timing_6.has_value());
    EXPECT_EQ(timing_6.value_if()->dropped_intervals, stats.dropped_intervals);
}

/// @brief Immutable disabled capture avoids allocating queries and emits no loss or sample.
TEST(gpu_timing, disabled_capture_has_no_query_side_effects)
{
    auto capture = std::make_shared<diagnostics::profiler>(diagnostics::profiling_options{false});
    device graphics{{adapter_preference::software}, {}, {{}, capture}};
    resource_store resources{graphics};
    pass_renderer passes{resources};
    pass_description description;
    const auto created_texture_3 = resources.try_create_texture({8, 8, texture_role::color_target});
    ASSERT_TRUE(created_texture_3.has_value());
    description.color.target = *created_texture_3.value_if();
    ASSERT_TRUE(atlas::renderer::tests::completed(
        resources, passes.try_submit(frame_plan{std::array{description}})));
    ASSERT_TRUE(passes.try_collect().has_value());
    const auto timing_7 = passes.try_gpu_timing();
    ASSERT_TRUE(timing_7.has_value());
    EXPECT_EQ(timing_7.value_if()->completed_frames, 0U);
    const auto timing_8 = passes.try_gpu_timing();
    ASSERT_TRUE(timing_8.has_value());
    EXPECT_EQ(timing_8.value_if()->dropped_intervals, 0U);
    EXPECT_EQ(capture->statistics().recorded, 0U);
    const auto errors_3 = graphics.try_debug_error_count();
    ASSERT_TRUE(errors_3.has_value());
    EXPECT_EQ(*errors_3.value_if(), 0U);
}

/// @brief Full capture storage loses observations explicitly while rendering still completes.
TEST(gpu_timing, accounts_for_saturated_capture_without_losing_rendering)
{
    auto capture = std::make_shared<diagnostics::profiler>(diagnostics::profiling_options{true, 1});
    ASSERT_TRUE(capture->counter("prefill", "test", 1));
    device graphics{{adapter_preference::software}, {}, {{}, capture}};
    resource_store resources{graphics};
    pass_renderer passes{resources};
    pass_description description;
    const auto created_texture_4 = resources.try_create_texture({8, 8, texture_role::color_target});
    ASSERT_TRUE(created_texture_4.has_value());
    description.color.target = *created_texture_4.value_if();
    ASSERT_TRUE(atlas::renderer::tests::completed(
        resources, passes.try_submit(frame_plan{std::array{description}})));
    ASSERT_TRUE(passes.try_collect().has_value());
    const auto timing_9 = passes.try_gpu_timing();
    ASSERT_TRUE(timing_9.has_value());
    EXPECT_EQ(timing_9.value_if()->completed_frames,
              diagnostics::instrumentation_enabled ? 1U : 0U);
    const auto timing_10 = passes.try_gpu_timing();
    ASSERT_TRUE(timing_10.has_value());
    EXPECT_EQ(timing_10.value_if()->completed_passes, 0U);
    const auto timing_11 = passes.try_gpu_timing();
    ASSERT_TRUE(timing_11.has_value());
    EXPECT_EQ(timing_11.value_if()->dropped_intervals,
              diagnostics::instrumentation_enabled ? 2U : 0U);
    EXPECT_EQ(capture->statistics().recorded, 1U);
    EXPECT_EQ(capture->statistics().dropped > 0, diagnostics::instrumentation_enabled);
    const auto errors_4 = graphics.try_debug_error_count();
    ASSERT_TRUE(errors_4.has_value());
    EXPECT_EQ(*errors_4.value_if(), 0U);
}
} // namespace atlas::renderer::tests
