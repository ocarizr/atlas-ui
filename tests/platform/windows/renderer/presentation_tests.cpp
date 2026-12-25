/** @file @brief WARP integration tests verify real GPU pixels and native lifetimes. */
#include "checked_error.hpp"
#include <atlas/renderer/renderer.hpp>
#include <atlas/window/window.hpp>
#include <future>
#include <gtest/gtest.h>

namespace atlas::renderer::tests
{
/// @brief Each case owns an isolated hidden window, software device and drained surface.
class presentation_test : public ::testing::Test
{
  protected:
    window::window target{{"Atlas integration", 160, 120, false}}; ///< Independent native client.
    device graphics{{adapter_preference::software}}; ///< Deterministic software graphics backend.
    presentation_surface surface{
        graphics, target, {2, false}}; ///< Bounded independently fenced slots.

    /// @brief Signal and wait for all earlier commands on the graphics queue.
    void TearDown() override
    {
        ASSERT_TRUE(graphics.try_wait_idle().has_value());
        const auto errors = graphics.try_debug_error_count();
        ASSERT_TRUE(errors.has_value());
        EXPECT_EQ(*errors.value_if(), 0U);
    }
};

/// @brief Exercise both supported buffering depths with independent per-test native lifetimes.
class buffering_test : public ::testing::TestWithParam<std::uint32_t>
{
};

/// @brief Reusing completed allocators preserves the latest frame across wraparound.
TEST_P(buffering_test, wraps_frame_slots_with_preserved_readback)
{
    window::window target{{"Buffering", 83, 61, false}};
    device graphics{{adapter_preference::software}};
    presentation_surface surface{graphics, target, {GetParam(), false}};
    for (std::uint32_t frame = 0; frame < GetParam() * 3; ++frame)
    {
        ASSERT_TRUE(surface.try_render_frame({{0, 1, 0, 1}, false}).has_value());
    }

    const auto readback = surface.try_readback_last_frame();
    ASSERT_TRUE(readback.has_value());
    EXPECT_EQ(readback.value_if()->rgba[1], 255);
    ASSERT_TRUE(graphics.try_wait_idle().has_value());
    const auto errors_2 = graphics.try_debug_error_count();
    ASSERT_TRUE(errors_2.has_value());
    EXPECT_EQ(*errors_2.value_if(), 0U);
}

INSTANTIATE_TEST_SUITE_P(supported, buffering_test, ::testing::Values(2U, 3U));

/// @brief Readback includes row-pitch padding removal and normalized color conversion.
TEST_F(presentation_test, reads_actual_clear_pixels)
{
    ASSERT_TRUE(surface.try_render_frame({{0.25F, 0.5F, 0.75F, 1}, false}).has_value());
    const auto image_result = surface.try_readback_last_frame();
    ASSERT_TRUE(image_result.has_value());
    const auto image = *image_result.value_if();
    ASSERT_EQ(image.rgba.size(), 160U * 120U * 4U);
    for (std::size_t pixel = 0; pixel < image.rgba.size(); pixel += 4)
    {
        ASSERT_NEAR(image.rgba[pixel], 64, 1);
        ASSERT_NEAR(image.rgba[pixel + 1], 128, 1);
        ASSERT_NEAR(image.rgba[pixel + 2], 191, 1);
        ASSERT_EQ(image.rgba[pixel + 3], 255);
    }
}

/// @brief Rasterization changes the triangle interior and preserves a clear corner.
TEST_F(presentation_test, draws_triangle_and_reuses_completed_frame_slots)
{
    for (int frame = 0; frame < 8; ++frame)
    {
        ASSERT_TRUE(surface.try_render_frame({{0, 0, 0, 1}, true}).has_value());
    }

    const auto image_result = surface.try_readback_last_frame();
    ASSERT_TRUE(image_result.has_value());
    const auto image = *image_result.value_if();
    const auto center = (60U * 160U + 80U) * 4U;
    EXPECT_GT(image.rgba[center], 20);
    EXPECT_GT(image.rgba[center + 1], 20);
    EXPECT_GT(image.rgba[center + 2], 20);
    EXPECT_EQ(image.rgba[0], 0);
    const auto submitted_count = surface.try_submitted_frames();
    ASSERT_TRUE(submitted_count.has_value());
    EXPECT_EQ(*submitted_count.value_if(), 8U);
    const auto adapter = graphics.try_info();
    ASSERT_TRUE(adapter.has_value());
    EXPECT_TRUE(adapter.value_if()->software);
}

/// @brief Zero-size suspension does not submit work; resize invalidates stale captures.
TEST_F(presentation_test, resizes_suspends_and_restores)
{
    EXPECT_EQ(error_of(surface.try_readback_last_frame()), resource_errc::uninitialized);
    ASSERT_TRUE(surface.try_render_frame().has_value());
    ASSERT_TRUE(surface.try_resize({0, 0}).has_value());
    const auto rendered = surface.try_render_frame();
    ASSERT_TRUE(rendered.has_value());
    EXPECT_EQ(*rendered.value_if(), frame_result::suspended);
    const auto submitted_count_2 = surface.try_submitted_frames();
    ASSERT_TRUE(submitted_count_2.has_value());
    EXPECT_EQ(*submitted_count_2.value_if(), 1U);
    EXPECT_EQ(error_of(surface.try_readback_last_frame()), resource_errc::uninitialized);
    ASSERT_TRUE(target.resize(173, 97).ok());
    ASSERT_TRUE(target.poll_events().error.ok());
    ASSERT_TRUE(surface.try_resize({173, 97}).has_value());
    ASSERT_TRUE(surface.try_render_frame().has_value());
    const auto image_result = surface.try_readback_last_frame();
    ASSERT_TRUE(image_result.has_value());
    const auto image = *image_result.value_if();
    EXPECT_EQ(image.extent.width, 173U);
    EXPECT_EQ(image.rgba.size(), 173U * 97U * 4U);
}

/// @brief Rejected operations cannot enqueue GPU work or alter presentation state.
TEST_F(presentation_test, rejects_invalid_input_and_foreign_threads)
{
    EXPECT_EQ(error_of(surface.try_resize({16385, 1})), resource_errc::invalid_description);
    EXPECT_EQ(error_of(surface.try_render_frame({{-1, 0, 0, 1}, false})),
              resource_errc::invalid_description);
    const auto submitted_count_3 = surface.try_submitted_frames();
    ASSERT_TRUE(submitted_count_3.has_value());
    EXPECT_EQ(*submitted_count_3.value_if(), 0U);
    auto foreign = std::async(
        std::launch::async,
        [this]
        {
            EXPECT_EQ(error_of(surface.try_render_frame()), resource_errc::wrong_thread);
            EXPECT_EQ(error_of(surface.try_submitted_frames()), resource_errc::wrong_thread);
            EXPECT_EQ(target.poll_events().error.code, window::window_errc::wrong_thread);
            EXPECT_EQ(error_of(graphics.try_wait_idle()), device_errc::wrong_owner);
        });
    foreign.get();
    ASSERT_TRUE(surface.try_render_frame().has_value());
}

/// @brief Native close is explicit and prevents subsequent submission.
TEST_F(presentation_test, closing_surface_preserves_other_windows)
{
    window::window other{{"Other", 80, 60, false}};
    ASSERT_TRUE(other.valid());
    ASSERT_TRUE(target.request_close().ok());
    const auto rendered_2 = surface.try_render_frame();
    ASSERT_TRUE(rendered_2.has_value());
    EXPECT_EQ(*rendered_2.value_if(), frame_result::surface_closed);
    EXPECT_FALSE(other.poll_events().close_requested);
    const auto submitted_count_4 = surface.try_submitted_frames();
    ASSERT_TRUE(submitted_count_4.has_value());
    EXPECT_EQ(*submitted_count_4.value_if(), 0U);
}

/// @brief Surface pins native resources even if both public facades are released first.
TEST(renderer_lifetime_tests, retains_device_window_and_pmr_owner)
{
    auto memory = std::make_shared<std::pmr::synchronized_pool_resource>();
    std::weak_ptr<std::pmr::memory_resource> lifetime = memory;
    auto target =
        std::make_unique<window::window>(window::window_options{"Retained", 80, 60, false});
    auto graphics = std::make_unique<device>(device_options{adapter_preference::software}, memory);
    auto surface = std::make_unique<presentation_surface>(*graphics, *target);
    memory.reset();
    ASSERT_TRUE(surface->try_render_frame().has_value());
    graphics.reset();
    target.reset();
    EXPECT_FALSE(lifetime.expired());
    const auto rendered_3 = surface->try_render_frame();
    ASSERT_TRUE(rendered_3.has_value());
    EXPECT_EQ(*rendered_3.value_if(), frame_result::surface_closed);
    surface.reset();
    EXPECT_TRUE(lifetime.expired());
}
} // namespace atlas::renderer::tests
