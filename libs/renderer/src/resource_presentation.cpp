/** @file @brief Resource-to-surface presentation with fence-protected source ownership. */
#include "resource_store_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::renderer
{
/// @brief Suspend or resize on the owning coordinator.
resource_result<void> presentation_surface::try_resize(surface_extent extent) noexcept
{
    if (!backend_)
    {
        return resource_result<void>::failure(resource_errc::backend_failed);
    }

    if (!backend_->owns_thread())
    {
        return resource_result<void>::failure(resource_errc::wrong_thread);
    }

    if (!extent.valid())
    {
        return resource_result<void>::failure(resource_errc::invalid_description);
    }

    diagnostics::operation_measurement scope{diagnostics_, {"surface.resize", "renderer.cpu"}};
    auto measured = backend_->resize(extent);
    if (!measured.has_value())
    {
        scope.fail();
    }

    return measured;
}

/// @brief Reject invalid clear values and foreign callers before command recording.
resource_result<frame_result>
presentation_surface::try_render_frame(const frame_description& frame) noexcept
{
    if (!backend_)
    {
        return resource_result<frame_result>::failure(resource_errc::backend_failed);
    }

    if (!backend_->owns_thread())
    {
        return resource_result<frame_result>::failure(resource_errc::wrong_thread);
    }

    diagnostics::operation_measurement measurement{diagnostics_, {"surface.frame", "renderer.cpu"}};
    if (!frame.valid())
    {
        measurement.fail();
        return resource_result<frame_result>::failure(resource_errc::invalid_description);
    }

    auto presented = backend_->render(frame);
    if (!presented.has_value())
    {
        measurement.fail();
    }

    return presented;
}

/// @brief Reject an absent frame without beginning a staging copy.
resource_result<frame_image> presentation_surface::try_readback_last_frame() noexcept
{
    if (!backend_)
    {
        return resource_result<frame_image>::failure(resource_errc::backend_failed);
    }

    if (!backend_->owns_thread())
    {
        return resource_result<frame_image>::failure(resource_errc::wrong_thread);
    }

    if (!backend_->readable())
    {
        return resource_result<frame_image>::failure(resource_errc::uninitialized);
    }

    diagnostics::operation_measurement scope{diagnostics_,
                                             {"surface.readback", "renderer.cpu_wait"}};
    auto measured = backend_->readback();
    if (!measured.has_value())
    {
        scope.fail();
    }

    return measured;
}

/// @brief Report failed native commands without exposing an incomplete presentation.
resource_result<frame_result> presentation_surface::try_present(resource_store& resources,
                                                                texture_handle source) noexcept
{
    if (!backend_)
    {
        return resource_result<frame_result>::failure(resource_errc::backend_failed);
    }

    return copy_source(resources, source);
}

/// @brief Share source validation and successful fence publication.
resource_result<frame_result> presentation_surface::copy_source(resource_store& resources,
                                                                texture_handle source)
{
    using outcome = resource_result<frame_result>; ///< Validated swapchain response.
    const auto state = resources.try_state(source);
    if (const auto* error = state.error_if())
    {
        return outcome::failure(*error);
    }

    auto& entry = resources.impl_->entries[source.index];
    diagnostics::operation_measurement scope{diagnostics_,
                                             {"surface.present_source", "renderer.cpu"}};
    const auto format = entry.description.resolved_format();
    if (!entry.initialized)
    {
        scope.fail();
        return outcome::failure(resource_errc::uninitialized);
    }

    if (entry.description.mip_levels != 1 ||
        (format != texture_format::rgba8_unorm && format != texture_format::rgba8_srgb))
    {
        scope.fail();
        return outcome::failure(resource_errc::invalid_role);
    }

    const auto submitted = backend_->present(entry.allocation, entry.state, resources.impl_,
                                             resources.impl_->device->identity);
    if (const auto* error = submitted.error_if())
    {
        scope.fail();
        return outcome::failure(*error);
    }

    const auto& copied = *submitted.value_if();
    if (copied.fence != 0)
    {
        entry.last_use = copied.fence;
    }

    return outcome::success(copied.result);
}
} // namespace atlas::renderer
