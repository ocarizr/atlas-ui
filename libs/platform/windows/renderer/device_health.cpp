/** @file @brief Explicit fail-stop device loss; resource reconstruction belongs to composition. */
#include "native_renderer.hpp"
#include "surface_backend.hpp"

namespace atlas::renderer::detail
{
/// @brief Preserve HRESULT bits while translating common terminal failure classes.
device_status native_device::health() const
{
    const auto reason = gpu->GetDeviceRemovedReason();
    if (SUCCEEDED(reason))
    {
        return {};
    }

    device_condition condition = device_condition::driver_error;
    if (reason == DXGI_ERROR_DEVICE_REMOVED)
    {
        condition = device_condition::removed;
    }
    else if (reason == DXGI_ERROR_DEVICE_RESET)
    {
        condition = device_condition::reset;
    }
    else if (reason == DXGI_ERROR_DEVICE_HUNG)
    {
        condition = device_condition::hung;
    }

    return {condition, static_cast<std::uint32_t>(reason)};
}
} // namespace atlas::renderer::detail
