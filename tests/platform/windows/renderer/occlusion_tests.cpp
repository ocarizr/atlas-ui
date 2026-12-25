/** @file @brief Controlled DXGI occlusion prevents redundant submissions and resumes cleanly. */
#include "native_renderer.hpp"
#include <atlas/window/window.hpp>
#include <gtest/gtest.h>

namespace atlas::renderer::tests
{
/// @brief Actual D3D12 commands with deterministic presentation statuses instead of desktop timing.
class scripted_surface final : public detail::native_surface
{
  public:
    using native_surface::native_surface; ///< Preserve native initialization/lifetime.
    bool fail_probe = false;              ///< Force a recoverable native probe error.
    bool visible = false;   ///< Controlled visibility independent of hosted desktop composition.
    std::size_t probes = 0; ///< Non-rendering visibility probes.

    HRESULT present_native(bool probe) override
    {
        if (probe)
        {
            ++probes;
            if (fail_probe)
            {
                return E_FAIL;
            }
        }

        return visible ? S_OK : DXGI_STATUS_OCCLUDED;
    } ///< Only this boundary is simulated; recorded commands and fences are real.
};

/// @brief Repeated occlusion polls never advance the graphics submission count.
TEST(presentation_occlusion, probes_without_recording_until_visible)
{
    window::window target{{"Occlusion", 240, 180, false}};
    device graphics{{adapter_preference::software}};
    auto context = std::static_pointer_cast<detail::native_device>(
        detail::device_access::try_retain(graphics));
    scripted_surface surface{context, window::detail::window_access::retain(target), {}};
    ASSERT_TRUE(surface.initialize());
    const auto first = surface.render({});
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(*first.value_if(), frame_result::occluded);
    EXPECT_EQ(surface.submitted(), 1U);
    const auto second = surface.render({});
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(*second.value_if(), frame_result::occluded);
    EXPECT_EQ(surface.submitted(), 1U);
    EXPECT_EQ(surface.probes, 1U);
    surface.fail_probe = true;
    const auto failed = surface.render({});
    ASSERT_NE(failed.error_if(), nullptr);
    EXPECT_EQ(*failed.error_if(), resource_errc::backend_failed);
    EXPECT_EQ(surface.submitted(), 1U);
    surface.fail_probe = false;
    surface.visible = true;
    const auto third = surface.render({});
    ASSERT_TRUE(third.has_value());
    EXPECT_EQ(*third.value_if(), frame_result::presented);
    EXPECT_EQ(surface.submitted(), 2U);
    EXPECT_EQ(surface.probes, 3U);
    ASSERT_TRUE(graphics.try_wait_idle().has_value());
    const auto errors = graphics.try_debug_error_count();
    ASSERT_TRUE(errors.has_value());
    EXPECT_EQ(*errors.value_if(), 0U);
}
} // namespace atlas::renderer::tests
