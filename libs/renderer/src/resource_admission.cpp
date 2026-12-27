/** @file @brief Validate descriptor and upload transactions before native submission. */
#include "resource_admission.hpp"
#include <bit>

namespace atlas::renderer
{
/// @brief Share validation between checked admission and legacy diagnostics.
texture_error check_texture(const texture_description& source) noexcept
{
    const auto& [width, height, role, format, mip_levels] = source;
    if (width == 0 || height == 0 || width > 16384 || height > 16384 ||
        (role != texture_role::sampled && role != texture_role::color_target &&
         role != texture_role::depth_target))
    {
        return texture_error::extent;
    }

    const auto storage = source.resolved_format();
    const bool rgba =
        storage == texture_format::rgba8_unorm || storage == texture_format::rgba8_srgb;
    if ((role == texture_role::depth_target && storage != texture_format::d32_float) ||
        (role == texture_role::color_target && !rgba) ||
        (role == texture_role::sampled && !rgba && storage != texture_format::r8_unorm))
    {
        return texture_error::format;
    }

    if (mip_levels == 0 || mip_levels > std::bit_width(std::max(width, height)) ||
        (role != texture_role::sampled && mip_levels != 1))
    {
        return texture_error::mips;
    }

    return texture_error::none;
}

/// @brief Check texture constraints without allocating native resources.
bool texture_description::valid() const noexcept
{
    return check_texture(*this) == texture_error::none;
}

/// @brief Publish descriptor ownership only after the native view is available.
resource_result<descriptor_handle> resource_store::impl::allocate_view(resource_entry& parent,
                                                                       std::uint32_t texture_index)
{
    diagnostics::operation_measurement scope{destinations,
                                             {"resource.create_view", "renderer.cpu"}};
    const auto found = std::find_if(
        descriptors.begin(), descriptors.end(),
        [](const auto& value)
        {
            return !value.occupied && value.generation != std::numeric_limits<std::uint64_t>::max();
        });
    if (found == descriptors.end())
    {
        scope.fail();
        return resource_result<descriptor_handle>::failure(resource_errc::capacity_exceeded);
    }

    const auto index = static_cast<std::uint32_t>(found - descriptors.begin());
    if (!backend->view(parent.allocation, index))
    {
        scope.fail();
        return resource_result<descriptor_handle>::failure(resource_errc::device_lost);
    }

    found->occupied = true;
    found->live = true;
    found->resource = texture_index;
    found->last_use = parent.last_use;
    ++parent.views;
    return resource_result<descriptor_handle>::success(
        descriptor_handle{identity, index, found->generation});
}
} // namespace atlas::renderer
