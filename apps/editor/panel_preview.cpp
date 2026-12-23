/** @file @brief Fit read-only canvases and compose the selected preview at its paint depth. */
#include "panel_preview.hpp"
#include "panel_scene.hpp"
#include <algorithm>

namespace atlas::editor
{
/// @brief Build one untextured logical rectangle for editor-only feedback.
ui::paint_quad flat_quad(ui::layout_rect bounds, ui::layout_rect clip, ui::rgba color)
{
    const ui::paint_vertex a{{bounds.x, bounds.y}, {}, color};
    const ui::paint_vertex b{{bounds.x + bounds.width, bounds.y}, {}, color};
    const ui::paint_vertex c{{bounds.x, bounds.y + bounds.height}, {}, color};
    const ui::paint_vertex d{{bounds.x + bounds.width, bounds.y + bounds.height}, {}, color};
    return {{}, bounds, clip, 0, {a, b, c, c, b, d}};
}

namespace
{
/// @brief Draw an outline inside the clipped preview without covering its caption.
void append_outline(editor_frame& result, const panel_plan& plan, ui::layout_rect bounds,
                    ui::rgba color, float edge)
{
    const auto box = ui::intersect_clip(bounds, plan.preview);
    if (box.width <= edge || box.height <= edge)
    {
        return;
    }

    for (const auto side : {ui::layout_rect{box.x, box.y, box.width, edge},
                            ui::layout_rect{box.x, box.y + box.height - edge, box.width, edge},
                            ui::layout_rect{box.x, box.y, edge, box.height},
                            ui::layout_rect{box.x + box.width - edge, box.y, edge, box.height}})
    {
        result.quads.push_back(flat_quad(side, plan.preview, color));
    }
}

/// @brief Mark exposed semantic regions and then emphasize the active selection.
void append_preview_outlines(editor_frame& result, const panel_plan& plan,
                             const ui::layout_snapshot& preview_geometry)
{
    if (!plan.palette)
    {
        return;
    }

    if (!plan.semantic_outlines.empty())
    {
        const auto color = plan.palette->color(plan.palette->find("muted_text"));
        for (const auto bounds : plan.semantic_outlines)
        {
            append_outline(result, plan, bounds, color, 1.F);
        }
    }

    if (const auto geometry = preview_geometry.find(plan.preview_selection); geometry)
    {
        append_outline(result, plan, geometry->bounds,
                       plan.palette->color(plan.palette->find("accent")), 1.5F);
    }
}

/// @brief Fit the authored canvas into a read-only dock while retaining its layout dimensions.
void append_fitted_preview(editor_frame& frame, const panel_plan& plan, ui::element_tree& tree,
                           ui::layout_engine& layout, ui::paint_engine& paint,
                           std::vector<preview_caption>& captions)
{
    const auto canvas = *plan.fitted_preview;
    const auto target = plan.preview;
    const auto scale = std::min({1.F, target.width / canvas.width, target.height / canvas.height});
    const auto x = target.x + (target.width - canvas.width * scale) / 2.F;
    const auto y = target.y + (target.height - canvas.height * scale) / 2.F;
    const auto geometry = layout.update(tree, {0, 0, canvas.width, canvas.height});
    const auto source = tree.snapshot();
    const auto packet = paint.calculate(source, geometry);
    const preview_transform transform{x, y, scale};
    collect_captions(captions, tree, source, geometry, target, transform,
                     plan.localized_caption ? &*plan.localized_caption : nullptr);
    for (auto quad : packet.quads())
    {
        quad.bounds = transform(quad.bounds);
        quad.clip = ui::intersect_clip(transform(quad.clip), target);
        for (auto& vertex : quad.vertices)
        {
            vertex.position = transform(vertex.position);
        }

        frame.quads.push_back(quad);
    }
}
} // namespace

/// @brief Retain picking geometry only for the live Designer preview.
std::vector<preview_caption>
panel_scene::append_preview(editor_frame& result, const panel_plan& plan, ui::element_tree& preview,
                            ui::layout_engine& layout, ui::paint_engine& paint)
{
    tool_begin_ = result.quads.size();
    std::vector<preview_caption> captions;
    if (plan.flow_preview)
    {
        result.quads.insert(result.quads.end(), plan.flow_preview->begin(),
                            plan.flow_preview->end());
    }
    else if (plan.tool)
    {
        tool_visible_ = true;
        result.quads.insert(result.quads.end(), plan.tool->quads().begin(),
                            plan.tool->quads().end());
    }
    else if (plan.fitted_preview)
    {
        append_fitted_preview(result, plan, preview, layout, paint, captions);
    }
    else
    {
        const auto preview_geometry = layout.update(preview, plan.preview);
        const auto source = preview.snapshot();
        preview_paint_ = paint.calculate(source, preview_geometry);
        collect_captions(captions, preview, source, preview_geometry, plan.preview);
        result.quads.insert(result.quads.end(), preview_paint_.quads().begin(),
                            preview_paint_.quads().end());
        append_preview_outlines(result, plan, preview_geometry);
    }

    for (auto index = tool_begin_; index < result.quads.size(); ++index)
    {
        auto& item = result.quads.at(index);
        if (const auto found = std::ranges::find(plan.document_images, item.target,
                                                 &document_image_target::element);
            found != plan.document_images.end())
        {
            item.texture = found->key;
        }
        else if (item.material && item.material->kind == ui::material_kind::texture &&
                 item.texture == 0)
        {
            item.material.reset();
        }
    }

    return captions;
}
} // namespace atlas::editor
