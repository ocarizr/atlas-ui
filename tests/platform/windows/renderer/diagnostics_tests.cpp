/** @file @brief Native graphics CPU scopes are independently injectable and exportable. */
#include "checked_error.hpp"
#include "submission_checks.hpp"
#include <atlas/renderer/passes.hpp>
#include <atlas/renderer/renderer.hpp>
#include <atlas/window/window.hpp>
#include <gtest/gtest.h>
#include <sstream>

namespace atlas::renderer::tests
{
/// @brief Valid and rejected frames preserve their behavior while optional capture records CPU
/// work.
TEST(renderer_diagnostics_tests, captures_frames_and_validation_failures)
{
    auto capture = std::make_shared<diagnostics::profiler>();
    {
        window::window target{{"Diagnostics", 80, 60, false}};
        device graphics{{adapter_preference::software}, {}, {{}, capture}};
        presentation_surface surface{graphics, target};
        ASSERT_TRUE(surface.try_render_frame().has_value());
        EXPECT_EQ(error_of(surface.try_render_frame({{-1, 0, 0, 1}, false})),
                  resource_errc::invalid_description);
        const auto submitted_count = surface.try_submitted_frames();
        ASSERT_TRUE(submitted_count.has_value());
        EXPECT_EQ(*submitted_count.value_if(), 1U);
        resource_store resources{graphics};
        pass_renderer renderer{resources};
        pass_description pass;
        const auto extent = target.state();
        const auto created_texture =
            resources.try_create_texture({extent.width, extent.height, texture_role::color_target});
        ASSERT_TRUE(created_texture.has_value());
        pass.color.target = *created_texture.value_if();
        const std::array passes{pass};
        ASSERT_TRUE(
            atlas::renderer::tests::completed(resources, renderer.try_submit(frame_plan{passes})));
        ASSERT_TRUE(surface.try_present(resources, pass.color.target).has_value());
    }
    std::ostringstream trace;
    EXPECT_TRUE(capture->write_chrome_trace(trace));
    EXPECT_EQ(trace.str().find("surface.frame") != std::string::npos,
              diagnostics::instrumentation_enabled);
    EXPECT_EQ(trace.str().find("surface.shutdown") != std::string::npos,
              diagnostics::instrumentation_enabled);
    EXPECT_EQ(trace.str().find("pass.submit") != std::string::npos,
              diagnostics::instrumentation_enabled);
    EXPECT_EQ(trace.str().find("surface.present_source") != std::string::npos,
              diagnostics::instrumentation_enabled);
    EXPECT_EQ(trace.str().find("\"result\":\"failed\"") != std::string::npos,
              diagnostics::instrumentation_enabled);
}
} // namespace atlas::renderer::tests
