/** @file @brief Texture and allocation admission shared by resource operations. */
#pragma once
#include "resource_store_state.hpp"

namespace atlas::renderer
{
/// @brief Classify the first invalid texture constraint in declaration order.
enum class texture_error : std::uint8_t
{
    none,   ///< All fields define a supported texture.
    extent, ///< Dimensions or role are outside their range.
    format, ///< Format disagrees with the selected role.
    mips    ///< Mip count cannot fit the available levels.
};

/// @brief Return the first invalid texture field group.
texture_error check_texture(const texture_description& source) noexcept;

/// @brief Allocate native storage only after verifying both registry and byte capacity.
template <class Tag, class Description>
resource_result<resource_handle<Tag>> resource_store::impl::allocate(Description description)
{
    using outcome =
        resource_result<resource_handle<Tag>>; ///< Admitted registry slot or rejected allocation.
    diagnostics::operation_measurement scope{destinations, {"resource.create", "renderer.cpu"}};
    const auto found =
        std::find_if(entries.begin(), entries.end(),
                     [](const auto& entry)
                     {
                         return !entry.allocation &&
                                entry.generation != std::numeric_limits<std::uint64_t>::max();
                     });
    if (found == entries.end())
    {
        scope.fail();
        return outcome::failure(resource_errc::capacity_exceeded);
    }

    if (device->health().lost())
    {
        scope.fail();
        return outcome::failure(resource_errc::device_lost);
    }

    const auto charge = backend->requirements(description);
    if (charge > limits.max_allocation_bytes - allocation_bytes)
    {
        scope.fail();
        return outcome::failure(resource_errc::allocation_budget);
    }

    std::size_t payload = 0;
    if constexpr (std::is_same_v<Tag, texture_tag>)
    {
        const auto bytes = description.try_payload_size();
        if (const auto* error = bytes.error_if())
        {
            scope.fail();
            return outcome::failure(*error);
        }

        payload = *bytes.value_if();
    }
    else
    {
        payload = description.size;
    }

    auto allocation = backend->create(description);
    if (!allocation)
    {
        scope.fail();
        return outcome::failure(device->health().lost() ? resource_errc::device_lost
                                                        : resource_errc::backend_failed);
    }

    found->payload = payload;
    found->allocation = std::move(allocation);
    found->charge = charge;
    if constexpr (std::is_same_v<Tag, texture_tag>)
    {
        found->texture = true;
        found->description = description;
    }
    else
    {
        found->texture = false;
    }

    found->live = true;
    found->initialized = false;
    found->last_use = 0;
    found->views = 0;
    found->state = resource_state::copy_destination;
    allocation_bytes += charge;
    return outcome::success(resource_handle<Tag>{
        identity, static_cast<std::uint32_t>(found - entries.begin()), found->generation});
}

} // namespace atlas::renderer
