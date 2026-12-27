/** @file @brief Generic renderer contracts and ownership. */
#include "surface_backend.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <atlas/renderer/renderer.hpp>
#include <atomic>
#include <cmath>
#include <limits>

namespace atlas::renderer
{
/// @brief Allocate provenance without wrapping back into earlier live handle identities.
std::uint64_t detail::next_identity()
{
    static std::atomic<std::uint64_t> next{1};
    auto value = next.load();
    do
    {
        if (value == std::numeric_limits<std::uint64_t>::max())
        {
            return 0;
        }
    } while (!next.compare_exchange_weak(value, value + 1));

    return value;
}

/// @brief Do not extend a native lifetime on a rejected thread.
std::shared_ptr<detail::device_backend> detail::device_access::try_retain(device& value) noexcept
{
    return value.backend_ && value.backend_->owns_thread() ? value.backend_ : nullptr;
}

/// @brief Reject reserved timeouts and unknown device policy values.
bool device_options::valid() const noexcept
{
    return gpu_wait_timeout_ms != 0 && gpu_wait_timeout_ms != 0xffffffffU &&
           (adapter == adapter_preference::prefer_hardware ||
            adapter == adapter_preference::software) &&
           (debug == debug_validation::disabled || debug == debug_validation::when_available ||
            debug == debug_validation::required);
}

namespace
{
/// @brief Only normalized finite color components can reach native submission.
bool valid_channel(float value) noexcept
{
    return std::isfinite(value) && value >= 0 && value <= 1;
}
} // namespace

/// @brief Require finite normalized values for all four clear components.
bool frame_description::valid() const noexcept
{
    return std::ranges::all_of(clear_color, valid_channel);
}

/// @brief Publish only after successful initialization of all native resources.
result<std::unique_ptr<device>, device_errc>
device::try_create(device_options options, std::shared_ptr<std::pmr::memory_resource> memory,
                   diagnostics::services destinations) noexcept
{
    using creation =
        result<std::unique_ptr<device>, device_errc>; ///< Initialized device ownership.
    auto graphics = std::make_unique<device>(options, std::move(memory), std::move(destinations));
    if (!graphics->backend_)
    {
        return creation::failure(graphics->failure_);
    }

    return creation::success(std::move(graphics));
}

/// @brief Construct the selected backend while retaining the CPU allocation resource.
device::device(device_options options, std::shared_ptr<std::pmr::memory_resource> memory,
               diagnostics::services destinations)
    : diagnostics_(std::move(destinations))
{
    diagnostics::operation_measurement scope{diagnostics_, {"device.initialize", "renderer.cpu"}};
    if (!options.valid())
    {
        failure_ = device_errc::invalid_options;
        scope.fail();
        return;
    }

    if (!backend_available())
    {
        failure_ = device_errc::unavailable;
        scope.fail();
        return;
    }

    backend_ = detail::make_device(options, std::move(memory));
    if (!backend_)
    {
        scope.fail();
        return;
    }

    diagnostics::write(diagnostics_, diagnostics::log_level::info, "renderer",
                       "Graphics device initialized");
}

/// @brief Release retained resources on the owner thread after outstanding work completes.
device::~device()
{
    diagnostics::operation_measurement scope{diagnostics_, {"device.release", "renderer.cpu"}};
    backend_.reset();
    diagnostics::write(diagnostics_, diagnostics::log_level::info, "renderer",
                       "Graphics device facade released");
}

/// @brief Retrieve a copy of the selected graphics adapter metadata.
result<device_info, device_errc> device::try_info() const noexcept
{
    using observation = result<device_info, device_errc>; ///< Validated device info.
    if (!backend_)
    {
        return observation::failure(failure_);
    }

    if (!backend_->owns_thread())
    {
        return observation::failure(device_errc::wrong_owner);
    }

    return observation::success(backend_->info());
}

/// @brief Distinguish a clean validation run from a failed diagnostics query.
result<std::uint64_t, device_errc> device::try_debug_error_count() const noexcept
{
    using observation = result<std::uint64_t, device_errc>; ///< Validation message count.
    if (!backend_)
    {
        return observation::failure(failure_);
    }

    if (!backend_->owns_thread())
    {
        return observation::failure(device_errc::wrong_owner);
    }

    return backend_->errors();
}

/// @brief Bound all native waits and distinguish terminal device loss.
result<void, device_errc> device::try_wait_idle() noexcept
{
    if (!backend_)
    {
        return result<void, device_errc>::failure(failure_);
    }

    diagnostics::operation_measurement scope{diagnostics_,
                                             {"device.wait_idle", "renderer.cpu_wait"}};
    auto measured = backend_->try_wait_idle();
    if (!measured.has_value())
    {
        scope.fail();
    }

    return measured;
}

/// @brief Publish a retained swapchain only after complete device-side setup.
result<std::unique_ptr<presentation_surface>, device_errc>
presentation_surface::try_create(device& graphics, const window::presentation_target& target,
                                 surface_options options) noexcept
{
    using creation =
        result<std::unique_ptr<presentation_surface>, device_errc>; ///< Initialized leased surface.
    auto surface = std::make_unique<presentation_surface>(graphics, target, options);
    if (!surface->backend_)
    {
        return creation::failure(surface->failure_);
    }

    return creation::success(std::move(surface));
}

/// @brief Reject access outside the single graphics coordinator thread.
presentation_surface::presentation_surface(device& graphics, window::window& target,
                                           surface_options options)
    : diagnostics_(graphics.diagnostics_)
{
    diagnostics::operation_measurement scope{diagnostics_, {"surface.initialize", "renderer.cpu"}};
    if (!graphics.backend_)
    {
        failure_ = graphics.failure_;
        scope.fail();
        return;
    }

    if (!graphics.backend_->owns_thread())
    {
        failure_ = device_errc::wrong_owner;
        scope.fail();
        return;
    }

    if (!options.valid())
    {
        failure_ = device_errc::invalid_options;
        scope.fail();
        return;
    }

    backend_ = detail::make_surface(graphics.backend_,
                                    window::detail::window_access::retain(target), options);
    if (!backend_)
    {
        scope.fail();
    }
}

/// @brief Release retained resources on the owner thread after outstanding work completes.
presentation_surface::presentation_surface(device& graphics,
                                           const window::presentation_target& target,
                                           surface_options options)
    : diagnostics_(graphics.diagnostics_)
{
    diagnostics::operation_measurement scope{diagnostics_, {"surface.initialize", "renderer.cpu"}};
    if (!graphics.backend_)
    {
        failure_ = graphics.failure_;
        scope.fail();
        return;
    }

    if (!graphics.backend_->owns_thread())
    {
        failure_ = device_errc::wrong_owner;
        scope.fail();
        return;
    }

    if (!options.valid())
    {
        failure_ = device_errc::invalid_options;
        scope.fail();
        return;
    }

    backend_ = detail::make_surface(graphics.backend_,
                                    window::detail::window_access::retain(target), options);
    if (!backend_)
    {
        scope.fail();
    }
}

/// @brief Release retained resources on the owner thread after outstanding work completes.
presentation_surface::~presentation_surface()
{
    diagnostics::operation_measurement scope{diagnostics_,
                                             {"surface.shutdown", "renderer.cpu_wait"}};
    backend_.reset();
    diagnostics::write(diagnostics_, diagnostics::log_level::info, "renderer",
                       "Presentation surface drained and released");
}

/// @brief Read only on the owning coordinator.
result<std::uint64_t, resource_errc> presentation_surface::try_submitted_frames() const noexcept
{
    using count_result = result<std::uint64_t, resource_errc>; ///< Device-local frame count.
    if (!backend_)
    {
        return count_result::failure(resource_errc::backend_failed);
    }

    if (!backend_->owns_thread())
    {
        return count_result::failure(resource_errc::wrong_thread);
    }

    return count_result::success(backend_->submitted());
}
} // namespace atlas::renderer
