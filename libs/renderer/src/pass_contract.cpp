/** @file @brief Platform-neutral shader input and immutable frame contracts. */
#include "pass_backend.hpp"
#include <algorithm>
#include <atlas/renderer/passes.hpp>
#include <cctype>

namespace atlas::renderer
{
namespace
{
/// @brief Restrict entry points to ordinary ASCII HLSL identifiers.
bool identifier(std::string_view value)
{
    const auto alpha = [](unsigned char character)
    {
        return std::isalpha(character) != 0 || character == '_';
    };
    return !value.empty() && value.size() <= 128 &&
           alpha(static_cast<unsigned char>(value.front())) &&
           std::all_of(value.begin(), value.end(),
                       [&](unsigned char character)
                       {
                           return alpha(character) || std::isdigit(character) != 0;
                       });
}

} // namespace

/// @brief Check source and binding policy before side effects.
bool pipeline_description::valid() const noexcept
{
    if ((program != shader_program::colored && program != shader_program::textured &&
         program != shader_program::custom && program != shader_program::coverage) ||
        (blend != blend_mode::opaque && blend != blend_mode::straight_alpha &&
         blend != blend_mode::premultiplied_alpha) ||
        (depth != depth_mode::disabled && depth != depth_mode::read_write &&
         depth != depth_mode::read_only) ||
        (color_format != texture_format::rgba8_unorm && color_format != texture_format::rgba8_srgb))
    {
        return false;
    }

    if (pixel_parameters && program != shader_program::custom)
    {
        return false;
    }

    if (pixel_resources > pixel_resource_policy::constants_and_texture ||
        (pixel_resources != pixel_resource_policy::infer && !pixel_parameters) ||
        (builtin_vertex && program != shader_program::custom))
    {
        return false;
    }

    if (program == shader_program::custom &&
        (source.empty() || source.size() > 1024ULL * 1024 || !identifier(vertex_entry) ||
         !identifier(pixel_entry)))
    {
        return false;
    }

    return true;
}

/// @brief Deep-copy nested vectors to eliminate writable caller aliases.
frame_plan::frame_plan(std::span<const pass_description> passes)
    : passes_(std::make_shared<const std::vector<pass_description>>(passes.begin(), passes.end()))
{
}

/// @brief Borrow immutable storage whose lifetime is protected by any retained snapshot owner.
std::span<const pass_description> frame_plan::passes() const noexcept
{
    return *passes_;
}

/// @brief Bound platform command allocation and per-frame scratch requirements.
bool pass_limits::valid() const noexcept
{
    return max_pipelines > 0 && max_pipelines <= 4096 && max_passes > 0 && max_passes <= 1024 &&
           max_draws > 0 && max_draws <= 1048576 && max_frames > 0 && max_frames <= 64 &&
           max_recording_batches > 0 && max_recording_batches <= 64;
}

/// @brief Reject non-custom programs before entering the shader compiler.
resource_result<std::vector<pixel_constant>>
try_reflect_pixel_constants(const pipeline_description& description) noexcept
{
    using reflected = resource_result<std::vector<pixel_constant>>; ///< Checked b1 layout.
    if (!description.valid() || description.program != shader_program::custom ||
        !description.pixel_parameters)
    {
        return reflected::failure(resource_errc::invalid_description);
    }

    return detail::reflect_pixel_constants(description);
}
} // namespace atlas::renderer
