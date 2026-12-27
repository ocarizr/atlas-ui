/** @file @brief SDK-free builds report graphics as unavailable. */
#include "pass_backend.hpp"
#include "resource_backend.hpp"
#include "surface_backend.hpp"

namespace atlas::renderer
{
/// @brief Report the absence of the selected native compiler in a portable build.
resource_result<std::vector<pixel_constant>>
detail::reflect_pixel_constants(const pipeline_description&)
{
    return resource_result<std::vector<pixel_constant>>::failure(resource_errc::backend_failed);
}

/// @brief Reject native pass creation when no graphics implementation is selected.
std::unique_ptr<detail::pass_backend>
detail::make_pass_backend(const std::shared_ptr<resource_backend>&, pass_limits)
{
    return {};
}

/// @brief Resource operations cannot silently use a CPU substitute for a native GPU backend.
std::shared_ptr<detail::resource_backend>
detail::make_resource_backend(const std::shared_ptr<device_backend>&, resource_limits)
{
    return {};
}

/// @brief Report native backend availability without allocating graphics resources.
bool backend_available() noexcept
{
    return false;
}

/// @brief Construct the selected backend while retaining the CPU allocation resource.
std::shared_ptr<detail::device_backend>
detail::make_device(device_options, std::shared_ptr<std::pmr::memory_resource>&&)
{
    return {};
}

/// @brief Retain the device and native window when creating a presentation surface.
std::unique_ptr<detail::surface_backend>
detail::make_surface(const std::shared_ptr<device_backend>&,
                     std::shared_ptr<window::detail::presentation_backend>&&, surface_options)
{
    return {};
}

} // namespace atlas::renderer
