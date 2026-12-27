/** @file @brief Recolor cached chrome without rebuilding layout, input or glyph masks. */
#include "panel_scene.hpp"
#include <algorithm>
#include <array>

namespace atlas::editor
{
namespace
{
/// @brief Emit a four-corner stone facet in logical coordinates, clipped to its own panel.
void facet(editor_frame& frame, ui::layout_rect clip, ui::rgba color,
           const std::array<ui::layout_point, 4>& corners)
{
    const auto& [a, b, c, d] = corners;
    const ui::paint_vertex va{a, {}, color}, vb{b, {}, color}, vc{c, {}, color}, vd{d, {}, color};
    frame.quads.push_back({{}, clip, clip, 0, {va, vb, vc, vc, vb, vd}});
}
} // namespace

/// @brief Narrow, irregular bevels give panels a cut edge while editable surfaces stay smooth.
void panel_scene::append_stone_edges(editor_frame& frame, const ui::palette& palette) const
{
    if (stone_frames_.empty())
    {
        return;
    }

    auto edge = chrome_color(palette, "stone_edge");
    const auto shade = chrome_color(palette, "stone_shadow");
    for (const auto box : stone_frames_)
    {
        if (box.width < 14 || box.height < 10)
        {
            continue;
        }

        const float l = box.x, t = box.y, r = l + box.width, b = t + box.height;
        facet(frame, box, edge, {{{l + 4, t}, {r - 3, t}, {l + 6, t + 2}, {r - 5, t + 1}}});
        facet(frame, box, edge, {{{l, t + 4}, {l + 2, t + 3}, {l, b - 4}, {l + 1, b - 6}}});
        facet(frame, box, shade, {{{l + 2, b - 2}, {r - 6, b - 3}, {l + 5, b}, {r - 3, b}}});
        facet(frame, box, shade, {{{r - 2, t + 4}, {r, t + 2}, {r - 3, b - 3}, {r, b - 5}}});
        facet(frame, box, edge, {{{l, t + 4}, {l + 4, t}, {l + 1, t + 6}, {l + 7, t + 1}}});
        facet(frame, box, shade, {{{r - 7, b - 2}, {r - 2, b - 7}, {r - 4, b}, {r, b - 4}}});
        // A shallow flake breaks the long top cut without texturing the editing surface.
        const float chip = l + box.width * 0.68F;
        facet(frame, box, shade,
              {{{chip, t + 1}, {chip + 6, t}, {chip + 3, t + 3}, {chip + 8, t + 1}}});
    }

    edge[3] *= 0.65F;
    for (const auto box : field_edges_)
    {
        const float l = box.x, r = l + box.width, b = box.y + box.height;
        facet(frame, box, edge, {{{l, b - 1}, {r, b - 1}, {l, b}, {r, b}}});
    }
}

/// @brief Replace only chrome-owned ranges; document and Flow preview payloads stay untouched.
bool panel_scene::recolor(std::shared_ptr<const ui::palette> palette, chrome_paint_sources sources,
                          ui::paint_engine& painter)
{
    if (!palette || !palette_ || !palette_->compatible(*palette))
    {
        return false;
    }

    for (const auto& [target, slot] : colors_)
    {
        auto style = tree_.paint(target);
        const auto* color = palette->try_color(slot);
        if (!color)
        {
            return false;
        }

        style.color = *color;
        tree_.set_paint(target, style);
    }

    source_ = tree_.snapshot();
    const auto native = painter.calculate(source_, geometry_);
    const auto old = std::span{packet_->quads};
    const auto middle =
        tool_visible_ ? sources.tool : old.subspan(tool_begin_, text_begin_ - tool_begin_);
    const auto labels = old.subspan(text_begin_);
    auto candidate = std::make_shared<editor_frame>();
    candidate->viewport = packet_->viewport;
    candidate->atlas = packet_->atlas;
    candidate->base = packet_->base;
    candidate->drag = packet_->drag;
    candidate->quads.reserve(sources.shell.size() + native.quads().size() + middle.size() +
                             labels.size());
    const auto append = [&](std::span<const ui::paint_quad> range)
    {
        candidate->quads.insert(candidate->quads.end(), range.begin(), range.end());
    };
    append(sources.shell);
    append(native.quads());
    append_stone_edges(*candidate, *palette);
    const auto tool_begin = candidate->quads.size();
    append(middle);
    const auto text_begin = candidate->quads.size();
    append(labels);
    const auto text = chrome_color(*palette, "text");
    for (auto& quad : std::span{candidate->quads}.subspan(text_begin))
    {
        for (auto& vertex : quad.vertices)
        {
            vertex.color = text;
        }
    }

    for (const auto& [offset, count] : muted_labels_)
    {
        const auto muted = chrome_color(*palette, "muted_text");
        for (auto& quad : std::span{candidate->quads}.subspan(text_begin + offset, count))
        {
            for (auto& vertex : quad.vertices)
            {
                vertex.color = muted;
            }
        }
    }

    tool_begin_ = tool_begin;
    text_begin_ = text_begin;
    packet_ = std::move(candidate);
    palette_ = std::move(palette);
    return true;
}
} // namespace atlas::editor
