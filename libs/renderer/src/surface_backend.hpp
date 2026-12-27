/** @file @brief Private platform adapter for graphics ownership. */
#pragma once
#include "device_backend.hpp"
#include "window_backend.hpp"
#include <atlas/renderer/renderer.hpp>

namespace atlas::renderer
{
/// @brief Scheduled state declaration for SDK-free resource presentation.
enum class resource_state : std::uint8_t;
} // namespace atlas::renderer

namespace atlas::renderer::detail
{
/// @brief Opaque resource declaration for presentation copies.
class gpu_resource;

/// @brief Presentation may suspend without submitting GPU work.
struct surface_copy_result
{
    frame_result result;     ///< Native presentation status.
    std::uint64_t fence = 0; ///< Zero when no commands were submitted.
};

/// @brief Swapchain implementation with a retained queue and native window.
class surface_backend
{
  public:
    /// @brief Release retained resources on the owner thread after outstanding work completes.
    virtual ~surface_backend() = default;
    virtual bool
    owns_thread() const noexcept = 0;           ///< Query without touching mutable surface state.
    virtual bool readable() const noexcept = 0; ///< A frame has completed since resize.
    virtual result<void, resource_errc> resize(surface_extent extent) = 0; ///< Resize or suspend.
    virtual result<frame_result, resource_errc>
    render(const frame_description& frame) = 0; ///< Record and present.
    virtual result<surface_copy_result, resource_errc>
    present(const std::shared_ptr<gpu_resource>& source, resource_state state,
            std::shared_ptr<void> owner,
            std::uint64_t device_identity) = 0; ///< Copy a retained resource.
    virtual result<frame_image, resource_errc>
    readback() = 0;                              ///< Copy the previous backbuffer to CPU memory.
    virtual std::uint64_t submitted() const = 0; ///< Submitted frame count.
};

std::unique_ptr<surface_backend>
make_surface(const std::shared_ptr<device_backend>& device,
             std::shared_ptr<window::detail::presentation_backend>&& target,
             surface_options options); ///< Create retained surface.
} // namespace atlas::renderer::detail
