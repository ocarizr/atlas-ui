/** @file @brief Resident-key resolution, logical projection and adjacent draw preparation. */
#include "paint_draws.hpp"
#include "material_shader.hpp"
#include <algorithm>
#include <cmath>

namespace atlas::ui_renderer::detail
{
namespace
{
/// @brief Reject projection overflow rather than upload nonfinite vertex values.
std::optional<float> project(double value)
{
    if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
    {
        return std::nullopt;
    }

    return static_cast<float>(value);
}

/// @brief Logical viewport coordinates map to physical attachment pixel coverage.
renderer::pixel_rectangle scissor(ui::layout_rect clip, ui::layout_rect viewport,
                                  renderer::surface_extent extent)
{
    const auto edge =
        [](double position, double origin, double size, std::uint32_t pixels, bool end)
    {
        const auto scaled =
            std::clamp((position - origin) / size * pixels, 0.0, static_cast<double>(pixels));
        return static_cast<std::uint32_t>(end ? std::ceil(scaled) : std::floor(scaled));
    };
    return {edge(clip.x, viewport.x, viewport.width, extent.width, false),
            edge(clip.y, viewport.y, viewport.height, extent.height, false),
            edge(static_cast<double>(clip.x) + clip.width, viewport.x, viewport.width, extent.width,
                 true),
            edge(static_cast<double>(clip.y) + clip.height, viewport.y, viewport.height,
                 extent.height, true)};
}

/// @brief Merge only adjacent equal bindings/scissors; never sort transparent geometry.
bool compatible(const renderer::draw_packet& a, const renderer::draw_packet& b)
{
    const auto& x = *a.scissor;
    const auto& y = *b.scissor;
    return a.pipeline == b.pipeline && a.texture == b.texture && x.left == y.left &&
           x.top == y.top && x.right == y.right && x.bottom == y.bottom && a.tint == b.tint &&
           a.pixel_parameters == b.pixel_parameters;
}

/// @brief Resolve a prepared shader key before any buffer upload or native draw.
renderer::pipeline_handle select_pipeline(const ui::material_style& material,
                                          const paint_pipelines& pipelines)
{
    if (material.shader == 0)
    {
        return material.kind == ui::material_kind::shape ? pipelines.shape_material
                                                         : pipelines.texture_material;
    }

    const auto found = pipelines.custom.find(material.shader);
    if (found == pipelines.custom.end() || found->second.kind != material.kind)
    {
        return {};
    }

    if (found->second.pipeline.owner == 0)
    {
        return material.kind == ui::material_kind::shape ? pipelines.shape_material
                                                         : pipelines.texture_material;
    }

    return found->second.pipeline;
}

/// @brief Select the shader and pack the fixed parameter ABI for this material.
paint_result<bool> apply_material(const ui::paint_quad& quad, const paint_pipelines& pipelines,
                                  renderer::draw_packet& draw, float phase)
{
    draw.pipeline = quad.texture == 0 ? pipelines.solid : pipelines.textured;
    if (!quad.material)
    {
        return paint_result<bool>::success(false);
    }

    const auto& material = *quad.material;
    if (!ui::valid_material(material))
    {
        return paint_result<bool>::failure(paint_errc::material);
    }

    draw.tint = material.tint;
    draw.pipeline = select_pipeline(material, pipelines);
    if (!draw.pipeline.owner)
    {
        return paint_result<bool>::failure(paint_errc::shader);
    }

    // Use the same ABI table as shader reflection so aliases and sampled values cannot drift.
    auto values = material;
    const auto channels = material_channels(material.kind);
    std::ranges::transform(channels, draw.pixel_parameters.begin(),
                           [&](ui::property slot)
                           {
                               const auto value = *ui::try_material_value(values, slot);
                               return slot == ui::property::material_phase ? value + phase : value;
                           });
    if (material.kind == ui::material_kind::texture)
    {
        if (quad.texture == 0)
        {
            return paint_result<bool>::failure(paint_errc::material);
        }

        return paint_result<bool>::success(false);
    }

    if (quad.texture != 0)
    {
        return paint_result<bool>::failure(paint_errc::material);
    }

    return paint_result<bool>::success(true);
}

/// @brief Project a quad into the pre-admitted upload array without partial submission.
bool append_vertices(const ui::paint_quad& quad, ui::layout_rect viewport, bool shape,
                     draw_preparation& output)
{
    constexpr std::array<std::array<float, 2>, 6> local{
        {{0, 0}, {1, 0}, {0, 1}, {0, 1}, {1, 0}, {1, 1}}};
    for (std::size_t index = 0; index < quad.vertices.size(); ++index)
    {
        const auto& value = quad.vertices[index];
        const auto x =
            project((static_cast<double>(value.position.x) - viewport.x) / viewport.width * 2 - 1);
        const auto y =
            project(1 - (static_cast<double>(value.position.y) - viewport.y) / viewport.height * 2);
        if (!x || !y)
        {
            return false;
        }

        std::construct_at(
            output.vertices.data() + output.count,
            renderer::vertex{{*x, *y, 0},
                             value.color,
                             shape ? local[index] : std::array{value.uv.x, value.uv.y}});
        ++output.count;
    }

    return true;
}
} // namespace

/// @brief Validate keys and compute all CPU vertices before any GPU resource allocation.
paint_result<void> prepare_draws(paint_list list, renderer::texture_handle target,
                                 renderer::surface_extent extent,
                                 std::span<const texture_binding> textures,
                                 const paint_pipelines& pipelines, paint_scratch* memory,
                                 draw_preparation& output)
{
    const auto viewport = list.viewport;
    if (!ui::try_intersect_clip(viewport, viewport) || extent.width == 0 || extent.height == 0 ||
        viewport.width <= 0 || viewport.height <= 0 || list.quads.size() > 65536 ||
        textures.size() > 65536 || !std::isfinite(list.cosmetic_phase) || list.cosmetic_phase < 0 ||
        list.cosmetic_phase > 1)
    {
        return paint_result<void>::failure(paint_errc::request);
    }

    scratch_array<texture_binding> sorted{memory};
    if (!sorted.reserve(textures.size()) || !output.vertices.reserve(list.quads.size() * 6))
    {
        return paint_result<void>::failure(paint_errc::scratch);
    }

    const auto bindings = std::span{sorted.data(), textures.size()};
    std::uninitialized_copy(textures.begin(), textures.end(), bindings.begin());
    std::sort(bindings.begin(), bindings.end(),
              [](const auto& a, const auto& b)
              {
                  return a.key < b.key;
              });
    for (std::size_t i = 0; i < bindings.size(); ++i)
    {
        if (bindings[i].key == 0 || bindings[i].view.owner == 0 ||
            (i != 0 && bindings[i - 1].key == bindings[i].key))
        {
            return paint_result<void>::failure(paint_errc::binding);
        }
    }

    auto& pass = output.pass;
    pass.color.target = target;
    pass.color.clear_color = {0.04f, 0.05f, 0.08f, 1};
    pass.draws.reserve(list.quads.size());
    for (const auto& quad : list.quads)
    {
        const auto visible = ui::try_intersect_clip(quad.clip, viewport);
        if (!visible)
        {
            return paint_result<void>::failure(paint_errc::request);
        }

        const auto& clip = *visible;
        if (clip.width == 0 || clip.height == 0)
        {
            continue;
        }

        renderer::draw_packet draw;
        const auto material = apply_material(quad, pipelines, draw, list.cosmetic_phase);
        if (const auto* error = material.error_if())
        {
            return paint_result<void>::failure(*error);
        }

        const bool shape = *material.value_if();
        if (quad.texture != 0)
        {
            const auto binding = std::lower_bound(bindings.begin(), bindings.end(), quad.texture,
                                                  [](const auto& value, std::uint64_t key)
                                                  {
                                                      return value.key < key;
                                                  });
            if (binding == bindings.end() || binding->key != quad.texture)
            {
                return paint_result<void>::failure(paint_errc::binding);
            }

            draw.texture = binding->view;
        }

        draw.first_vertex = static_cast<std::uint32_t>(output.count);
        draw.vertex_count = 6;
        draw.scissor = scissor(clip, viewport, extent);
        if (!append_vertices(quad, viewport, shape, output))
        {
            return paint_result<void>::failure(paint_errc::projection);
        }

        if (!pass.draws.empty() && compatible(pass.draws.back(), draw))
        {
            pass.draws.back().vertex_count += 6;
        }
        else
        {
            pass.draws.push_back(draw);
        }
    }

    return paint_result<void>::success();
}
} // namespace atlas::ui_renderer::detail
