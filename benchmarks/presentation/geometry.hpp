/** @file @brief Fixed triangle order for offscreen presentation measurements. */
#pragma once
#include <atlas/ui_renderer/paint_renderer.hpp>

namespace atlas::presentation
{
inline constexpr ui::layout_rect viewport{0, 0, 16, 16}; ///< Physical and logical extents agree.

/// @brief One pixel inside both clip variants, with identical winding and UVs.
inline ui::paint_quad square(std::uint64_t key = 0)
{
    ui::paint_quad quad{};
    quad.texture = key;
    quad.bounds = {0, 0, 1, 1};
    quad.clip = viewport;
    constexpr std::array<ui::layout_point, 6> corners{
        {{0, 0}, {1, 0}, {0, 1}, {0, 1}, {1, 0}, {1, 1}}};
    for (std::size_t i = 0; i < corners.size(); ++i)
    {
        quad.vertices[i] = {corners[i], corners[i], {1, 1, 1, 1}};
    }

    return quad;
}

/// @brief Each executable owns one WARP device and drains before releasing its target.
struct offscreen
{
    renderer::device graphics{{renderer::adapter_preference::software,
                               renderer::debug_validation::disabled}}; ///< Software reference.
    renderer::resource_store resources{graphics}; ///< Coherent transfer and frame tokens.
    renderer::pass_renderer passes{resources};    ///< Reusable pass state.
    renderer::texture_handle target{};            ///< One 16 by 16 output.

    bool initialize()
    {
        const auto created =
            resources.try_create_texture({16, 16, renderer::texture_role::color_target});
        if (!created.has_value())
        {
            return false;
        }

        target = *created.value_if();
        return true;
    } ///< Check target admission.

    bool drain()
    {
        return graphics.try_wait_idle().has_value() && passes.try_collect().has_value() &&
               resources.try_collect().has_value();
    } ///< Retire all completed work.
};
} // namespace atlas::presentation
