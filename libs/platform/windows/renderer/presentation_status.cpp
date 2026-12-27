/** @file @brief Native presentation status boundary and non-rendering visibility probes. */
#include "native_renderer.hpp"

namespace atlas::renderer::detail
{
/// @brief Keep normal presentation and DXGI_PRESENT_TEST calls behind the same native boundary.
HRESULT native_surface::present_native(bool probe)
{
    return swapchain->Present(probe ? 0U : (options.vsync ? 1U : 0U),
                              probe ? DXGI_PRESENT_TEST : 0U);
}

/// @brief Only query visibility after a native occlusion result.
result<bool, resource_errc> native_surface::resume_if_visible()
{
    if (!occluded)
    {
        return result<bool, resource_errc>::success(true);
    }

    const auto status = present_native(true);
    if (FAILED(status))
    {
        return result<bool, resource_errc>::failure(
            context->health().lost() ? resource_errc::device_lost : resource_errc::backend_failed);
    }

    occluded = status == DXGI_STATUS_OCCLUDED;
    return result<bool, resource_errc>::success(!occluded);
}
} // namespace atlas::renderer::detail
