/** @file @brief Convert packed atlas placements into logical ordered paint quads. */
#include <algorithm>
#include <atlas/ui_text/paint.hpp>
#include <cmath>
#include <limits>

namespace atlas::ui_text
{
namespace
{
/// @brief Add rectangle edges without overflowing the finite renderer input contract.
std::array<ui::paint_vertex, 6> vertices(ui::layout_rect bounds, ui::layout_rect uv,
                                         const std::array<float, 4>& color)
{
    const ui::paint_vertex a{{bounds.x, bounds.y}, {uv.x, uv.y}, color};
    const ui::paint_vertex b{{bounds.x + bounds.width, bounds.y}, {uv.x + uv.width, uv.y}, color};
    const ui::paint_vertex c{{bounds.x + bounds.width, bounds.y + bounds.height},
                             {uv.x + uv.width, uv.y + uv.height},
                             color};
    const ui::paint_vertex d{{bounds.x, bounds.y + bounds.height}, {uv.x, uv.y + uv.height}, color};
    return {a, b, c, a, c, d};
}
} // namespace

/// @brief The caller controls painter order and the reserved key range for this atlas.
painted_glyphs glyph_quads(const glyph_atlas& atlas, const paint_label& label) noexcept
{
    if (!label.first_texture_key || !ui::try_intersect_clip(label.clip, label.clip) ||
        (!atlas.pages().empty() &&
         atlas.pages().size() - 1 >
             std::numeric_limits<std::uint64_t>::max() - label.first_texture_key) ||
        !std::isfinite(label.origin.x) || !std::isfinite(label.origin.y) ||
        !std::ranges::all_of(label.color,
                             [](float value)
                             {
                                 return value >= 0 && value <= 1;
                             }))
    {
        return painted_glyphs::failure(text_error{text_errc::request, "validate label placement"});
    }

    const auto placements = atlas.label(label.label);
    if (const auto* error = placements.error_if())
    {
        return painted_glyphs::failure(*error);
    }

    const auto glyphs = *placements.value_if();
    std::vector<ui::paint_quad> output;
    output.reserve(glyphs.size());
    for (const auto& glyph : glyphs)
    {
        auto bounds = glyph.bounds;
        bounds.x += label.origin.x;
        bounds.y += label.origin.y;
        const auto visible = ui::try_intersect_clip(bounds, label.clip);
        if (!visible)
        {
            return painted_glyphs::failure(
                text_error{text_errc::request, "translate glyph placement"});
        }

        if (visible->width > 0 && visible->height > 0)
        {
            auto tint = label.color;
            for (std::size_t i = 0; i < tint.size(); ++i)
            {
                tint[i] *= glyph.color[i];
            }

            output.push_back({{},
                              bounds,
                              label.clip,
                              label.first_texture_key + glyph.page,
                              vertices(bounds, glyph.uv, tint)});
        }
    }

    return painted_glyphs::success(std::move(output));
}
} // namespace atlas::ui_text
