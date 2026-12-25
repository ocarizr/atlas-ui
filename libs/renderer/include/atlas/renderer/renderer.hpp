/**
 * @file
 * @brief Thread-affine graphics device and presentation surfaces, independent of UI content.
 */
#pragma once
#include <array>
#include <atlas/diagnostics/services.hpp>
#include <atlas/result/result.hpp>
#include <cstdint>
#include <memory>
#include <memory_resource>
#include <string>
#include <vector>

namespace atlas::window
{
/// @brief Forward declaration of the platform-neutral native window facade.
class window;
class presentation_target; ///< Synchronized window lease for another graphics coordinator.
} // namespace atlas::window

namespace atlas::renderer
{
/// @brief Coordinator access, handle validation and backend errors for resource operations.
enum class resource_errc : std::uint8_t
{
    timeline_exhausted,       ///< No ordinary fence remains on the queue.
    device_lost,              ///< Terminal removal was observed before access.
    staging_budget,           ///< A full upload does not fit in the available staging ring.
    shader_compilation,       ///< Shader source was rejected by the compiler.
    invalid_shader_interface, ///< Shader reflection rejected the required binding layout.
    invalid_description,      ///< Invalid resource dimensions, role or limits.
    capacity_exceeded,        ///< No available resource or descriptor slot.
    allocation_budget,        ///< Aligned resource allocation would exceed the byte budget.
    invalid_batch_size,       ///< Batch is empty or exceeds the registry.
    invalid_payload,          ///< Upload byte count is invalid.
    invalid_role,             ///< The target requires a render pass.
    duplicate_target,         ///< An upload cannot initialize the same slot twice.
    cancelled,                ///< Admission was cancelled before GPU submission.
    uninitialized,            ///< Readback requires an initialized resource.
    invalid_mip,              ///< The selected mip is outside the texture.
    wrong_thread,             ///< Only the device coordinator can touch the registry.
    recording,      ///< Recording has pinned resource bindings during a joined submission.
    invalid_handle, ///< A foreign, retired or mismatched identity was supplied.
    invalid_token,  ///< The device has not issued this completion value.
    backend_failed  ///< The underlying resource operation was rejected.
};

/// @brief Shared GPU resource registry.
class resource_store;
/// @brief Typed texture identity without SDK types.
struct texture_tag;
/// @brief Generational resource identity declaration.
template <class Tag> struct resource_handle;
/// @brief Device adapter selection policy.
enum class adapter_preference : std::uint8_t
{
    /// @brief Try hardware adapters first and fall back to WARP if none can create a D3D12 device.
    prefer_hardware,
    /// @brief Select the WARP software adapter explicitly.
    software
};

/// @brief Terminal device-loss classification; automatic in-place recovery is not attempted.
enum class device_condition : std::uint8_t
{
    healthy,     ///< Native device remains usable.
    removed,     ///< Adapter/device was removed or explicitly invalidated.
    reset,       ///< Driver reset invalidated native resources.
    hung,        ///< GPU command execution failed to make progress.
    driver_error ///< Other terminal driver/device failure.
};

/// @brief Platform-neutral loss status; native_code preserves diagnostic bits without SDK types.
struct device_status
{
    device_condition condition = device_condition::healthy; ///< Current native health.
    std::uint32_t native_code = 0; ///< Zero for healthy; HRESULT bits on Windows.

    bool lost() const noexcept
    {
        return condition != device_condition::healthy;
    } ///< Terminal status.
};

/// @brief Optional native validation, with an explicit required mode for development.
enum class debug_validation : std::uint8_t
{
    /// @brief Do not request the native debug layer.
    disabled,
    /// @brief Enable native validation when the installed SDK provides it.
    when_available,
    /// @brief Fail initialization if native validation cannot be enabled.
    required
};

/// @brief Device-wide initialization and bounded coordinator waits.
struct device_options
{
    adapter_preference adapter =
        adapter_preference::prefer_hardware; ///< Fall back to software if needed.
    debug_validation debug =
        debug_validation::when_available;      ///< Report whether validation was enabled.
    std::uint32_t gpu_wait_timeout_ms = 5000;  ///< Diagnostic deadline, never a worker wait.
    [[nodiscard]] bool valid() const noexcept; ///< Check timeouts and supported enum values.
};

/// @brief Bounded buffering for one native presentation surface.
struct surface_options
{
    std::uint32_t frame_count = 2; ///< Two or three independently fenced frame slots.
    bool vsync = true;             ///< Synchronize presentation to display refresh.

    bool valid() const noexcept
    {
        return frame_count >= 2 && frame_count <= 3;
    } ///< Check swapchain capacity.
};

/// @brief Physical pixel dimensions; either zero dimension suspends rendering.
struct surface_extent
{
    std::uint32_t width = 0;  ///< Pixel width.
    std::uint32_t height = 0; ///< Pixel height.

    bool valid() const noexcept
    {
        return width <= 16384 && height <= 16384;
    } ///< Validate pixel bounds.
};

/// @brief Temporary foundation workload, replaced by draw packets in a later phase.
struct frame_description
{
    std::array<float, 4> clear_color{0.04F, 0.06F, 0.1F, 1.0F}; ///< Linear RGBA clear values.
    bool draw_triangle = true;   ///< Exercise a real graphics pipeline without UI dependencies.
    bool valid() const noexcept; ///< Check normalized clear components.
};
/// @brief Submission outcome; occluded and suspended surfaces should not busy-spin.
enum class frame_result : std::uint8_t
{
    /// @brief A graphics frame was submitted and presented.
    presented,
    /// @brief Presentation is occluded; the coordinator should wait before trying again.
    occluded,
    /// @brief The surface is minimized or has a zero extent; no commands were submitted.
    suspended,
    /// @brief The native owner requested close; no commands were submitted.
    surface_closed
};

/// @brief Diagnostic readback, with tightly packed RGBA8 rows from top to bottom.
struct frame_image
{
    surface_extent extent;          ///< Image extent.
    std::vector<std::uint8_t> rgba; ///< Owned CPU bytes, copied after GPU completion.
};

/// @brief Observable device selection and validation state.
struct device_info
{
    std::string adapter_name;        ///< UTF-8 adapter name.
    bool software = false;           ///< Whether the selected adapter is software.
    bool debug_layer_active = false; ///< Whether native validation was actually enabled.
};

bool backend_available() noexcept; ///< Whether the native graphics backend was compiled.

namespace detail
{
/// @brief Opaque graphics device implementation retained by presentation surfaces.
class device_backend;
/// @brief Opaque presentation implementation with exclusive coordinator access.
class surface_backend;
/// @brief Private bridge retaining a device for native integration tests and backends.
class device_access;
} // namespace detail

/// @brief Device admission and queue synchronization failures.
enum class device_errc : std::uint8_t
{
    invalid_options,       ///< An unsupported adapter, validation mode or timeout was supplied.
    unavailable,           ///< The selected build has no native graphics backend.
    initialization_failed, ///< Device allocation or backend creation failed.
    query_failed,          ///< The graphics backend could not provide the requested diagnostics.
    timeline_exhausted,    ///< No further non-sentinel fence values are available.
    wrong_owner,           ///< This call would access the device from a foreign thread.
    lost,       ///< The device reported terminal loss. Query try_status() for the native reason.
    wait_failed ///< A queue signal or wait failed without a terminal removal status.
};

/// @brief One graphics queue and fence timeline, used exclusively on its creating thread.
class device
{
  public:
    /// @brief Report creation failure without publishing any partially initialized device.
    static result<std::unique_ptr<device>, device_errc>
    try_create(device_options options = {}, std::shared_ptr<std::pmr::memory_resource> memory = {},
               diagnostics::services destinations = {}) noexcept;
    /// @brief Validate device options and retain the caller-selected CPU allocation resource.
    explicit device(device_options options = {},
                    std::shared_ptr<std::pmr::memory_resource> memory = {},
                    diagnostics::services destinations = {});
    ~device(); ///< Drain retained GPU work on the owner thread; device removal is terminal in phase
               ///< one.
    /// @brief Preserve unique, thread-affine ownership; copying is forbidden.
    device(const device&) = delete;
    /// @brief Preserve unique, thread-affine ownership; copying is forbidden.
    device& operator=(const device&) = delete;
    result<device_info, device_errc>
    try_info() const noexcept; ///< Check owner and query the native adapter.
    result<std::uint64_t, device_errc>
    try_debug_error_count() const noexcept; ///< Inspect the validation queue on the coordinator.
    result<device_status, device_errc> try_status() const noexcept; ///< Query terminal device loss.
    result<void, device_errc>
    initialization() const noexcept; ///< Inspect direct composition failures.
    /// @brief Wait on the owning coordinator, preserving device loss as a distinct result.
    result<void, device_errc> try_wait_idle() noexcept;

  private:
    diagnostics::services diagnostics_; ///< Retained optional logging and CPU capture endpoints.
    device_errc failure_ =
        device_errc::initialization_failed;           ///< Admission failure when no backend exists.
    std::shared_ptr<detail::device_backend> backend_; ///< Shared lifetime retained by surfaces.
    friend class presentation_surface;
    friend class resource_store;
    friend class detail::device_access;
};

/// @brief Native swapchain whose lifetime retains both device and window implementations.
class presentation_surface
{
  public:
    /// @brief Create a leased surface only on the device coordinator.
    static result<std::unique_ptr<presentation_surface>, device_errc>
    try_create(device& graphics, const window::presentation_target& target,
               surface_options options = {}) noexcept;
    /// @brief Reject invalid source resources before publishing presentation commands.
    result<frame_result, resource_errc> try_present(resource_store& resources,
                                                    resource_handle<texture_tag> source) noexcept;
    /// @brief Create presentation storage while retaining both native device and window lifetimes.
    presentation_surface(device& graphics, window::window& target, surface_options options = {});
    presentation_surface(
        device& graphics, const window::presentation_target& target,
        surface_options options = {}); ///< Main keeps the leased window alive and pumping.
    ~presentation_surface();           ///< Drain before releasing backbuffers.
    /// @brief Preserve unique, thread-affine ownership; copying is forbidden.
    presentation_surface(const presentation_surface&) = delete;
    /// @brief Preserve unique, thread-affine ownership; copying is forbidden.
    presentation_surface& operator=(const presentation_surface&) = delete;
    result<void, device_errc>
    initialization() const noexcept; ///< Inspect surface creation failure.
    result<void, resource_errc>
    try_resize(surface_extent extent) noexcept; ///< Resize only on the coordinator.
    result<frame_result, resource_errc>
    try_render_frame(const frame_description& frame = {}) noexcept; ///< Validate before recording.
    result<frame_image, resource_errc>
    try_readback_last_frame() noexcept; ///< Reject missing frames before readback.
    /// @brief Count executed graphics frames, excluding readback commands.
    result<std::uint64_t, resource_errc> try_submitted_frames() const noexcept;

  private:
    /// @brief Validate the source and extend the resource fence after a native copy.
    result<frame_result, resource_errc> copy_source(resource_store& resources,
                                                    resource_handle<texture_tag> source);
    diagnostics::services diagnostics_; ///< Endpoints retained from the creating device facade.
    device_errc failure_ =
        device_errc::initialization_failed; ///< Admission failure when no surface exists.
    std::unique_ptr<detail::surface_backend> backend_; ///< Opaque native surface.
};
} // namespace atlas::renderer
