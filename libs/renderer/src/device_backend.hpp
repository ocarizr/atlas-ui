/** @file @brief SDK-free device state and checked coordinator access. */
#pragma once
#include <atlas/renderer/renderer.hpp>
#include <thread>

namespace atlas::renderer::detail
{
std::uint64_t next_identity(); ///< Allocate a nonzero process-local provenance ID.

/// @brief Shared native queue implementation and owner guard.
class device_backend
{
  public:
    /// @brief Release retained resources on the owner thread after outstanding work completes.
    virtual ~device_backend() = default;

    /// @brief Observe coordinator ownership without accessing any native state.
    [[nodiscard]] bool owns_thread() const noexcept
    {
        return owner == std::this_thread::get_id();
    }

    virtual device_info info() const = 0; ///< Return adapter capabilities.

    virtual device_status health() const
    {
        return {};
    } ///< Portable health query without SDK types.

    virtual result<void, device_errc> try_wait_idle() noexcept = 0; ///< Complete queued GPU work.
    virtual result<std::uint64_t, device_errc> errors() const = 0;  ///< Native validation errors.
    std::thread::id owner = std::this_thread::get_id(); ///< Exclusive native coordinator.
    std::uint64_t identity = next_identity(); ///< Fence provenance shared by device consumers.
};

/// @brief Private SDK-free bridge; native callers downcast only within the platform boundary.
class device_access
{
  public:
    /// @brief Borrow only on the creating thread, returning null before touching GPU state.
    static std::shared_ptr<device_backend> try_retain(device& value) noexcept;
};

std::shared_ptr<device_backend>
make_device(device_options options,
            std::shared_ptr<std::pmr::memory_resource>&& memory); ///< Select backend.
} // namespace atlas::renderer::detail
