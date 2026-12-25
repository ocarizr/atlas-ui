/** @file @brief Typed terminal loss and SDK-free device health queries. */
#include "surface_backend.hpp"

namespace atlas::renderer
{
/// @brief Query device health without accessing a rejected or foreign device.
result<device_status, device_errc> device::try_status() const noexcept
{
    using observation = result<device_status, device_errc>; ///< Hardware status or access error.
    if (!backend_)
    {
        return observation::failure(failure_);
    }

    if (!backend_->owns_thread())
    {
        return observation::failure(device_errc::wrong_owner);
    }

    return observation::success(backend_->health());
}

/// @brief A failed direct device composition never owns a partial backend.
result<void, device_errc> device::initialization() const noexcept
{
    using admission = result<void, device_errc>; ///< Device construction outcome.
    return backend_ ? admission::success() : admission::failure(failure_);
}

/// @brief A failed direct surface composition never owns an incomplete swapchain.
result<void, device_errc> presentation_surface::initialization() const noexcept
{
    using admission = result<void, device_errc>; ///< Surface construction outcome.
    return backend_ ? admission::success() : admission::failure(failure_);
}
} // namespace atlas::renderer
