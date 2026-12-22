/** @file @brief Compatibility diagnostics for callers of the throwing submission API. */
#include "pass_renderer_state.hpp"

namespace atlas::renderer
{
/// @brief Preserve established exception categories while validation returns domain errors.
void pass_renderer::impl::reject(frame_errc error)
{
    switch (error)
    {
        case frame_errc::invalid_handle:
            resource_store::impl::reject_handle();

        case frame_errc::invalid_action:
        {
            throw std::invalid_argument("unsupported attachment action");
        }

        case frame_errc::uninitialized_load:
        {
            throw std::logic_error("attachment load requires initialized contents");
        }

        case frame_errc::invalid_color:
        {
            throw std::invalid_argument("clear color must be finite normalized RGBA");
        }

        case frame_errc::invalid_constants:
        {
            throw std::invalid_argument("draw constants must be finite");
        }

        case frame_errc::invalid_scissor:
        {
            throw std::invalid_argument("scissor exceeds attachment bounds");
        }

        case frame_errc::invalid_viewport:
        {
            throw std::invalid_argument("viewport exceeds attachment bounds");
        }

        case frame_errc::incompatible_depth:
        {
            throw std::invalid_argument("pipeline and depth attachment are incompatible");
        }

        case frame_errc::incompatible_format:
        {
            throw std::invalid_argument("pipeline color format does not match the attachment");
        }

        case frame_errc::invalid_vertices:
        {
            throw std::invalid_argument("draw requires initialized in-bounds triangle vertices");
        }

        case frame_errc::invalid_coverage:
        {
            throw std::invalid_argument("coverage shader requires a linear R8 texture");
        }

        case frame_errc::feedback:
        {
            throw std::invalid_argument("attachment feedback is forbidden");
        }

        case frame_errc::uninitialized_texture:
        {
            throw std::logic_error("texture input requires initialized stored contents");
        }

        case frame_errc::unexpected_texture:
        {
            throw std::invalid_argument("pipeline does not consume a texture binding");
        }

        case frame_errc::pass_limit:
        {
            throw std::length_error("frame pass limit exceeded");
        }

        case frame_errc::draw_limit:
        {
            throw std::length_error("frame draw limit exceeded");
        }

        case frame_errc::invalid_target:
        {
            throw std::invalid_argument("color attachment requires color_target allocation");
        }

        case frame_errc::invalid_depth:
        {
            throw std::invalid_argument("depth attachment role or extent mismatch");
        }

        case frame_errc::invalid_clear_depth:
        {
            throw std::invalid_argument("depth clear must be finite and normalized");
        }
    }

    std::terminate();
}
} // namespace atlas::renderer
