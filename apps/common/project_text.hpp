/** @file @brief Compose text box glyphs at the matching runtime layer boundary. */
#pragma once
#include <algorithm>
#include <atlas/ui/element_tree.hpp>
#include <atlas/ui/input_session.hpp>
#include <atlas/ui_images/image_renderer.hpp>
#include <atlas/ui_text/paint.hpp>

namespace atlas::application
{
/// @brief Retain GPU image identities while atlas coverage is unchanged.
class project_text
{
  public:
    /// @brief A fresh frame borrows no previous geometry.
    void begin(float density)
    {
        dpi_ = 96 * density;
        labels_.clear();
        placements_.clear();
    }

    /// @brief Capture visible fields before the owner releases the layer.
    void collect(ui::element_tree& tree, ui::input_session& input,
                 const ui::layout_snapshot& geometry, float opacity, ui::layout_rect clip,
                 std::size_t position)
    {
        for (const auto& item : geometry.items())
        {
            const auto* field = input.find_text_box(item.target);
            if (!field)
            {
                continue;
            }

            auto bounds = item.geometry.bounds;
            auto visible = ui::intersect_clip(bounds, clip);
            auto color = field->options().rich ? std::array<float, 4>{1, 1, 1, 1}
                                               : field->options().style.color;
            color[3] *= opacity;
            for (auto node = item.target; node.generation; node = tree.parent(node))
            {
                const auto state = tree.requested(node);
                color[3] *= state.visible ? state.opacity : 0.F;
                if (tree.paint(node).clip ||
                    std::holds_alternative<ui::scroll_layout>(tree.panel(node)))
                {
                    if (const auto ancestor = geometry.find(node))
                    {
                        visible = ui::intersect_clip(visible, ancestor->bounds);
                    }
                }
            }

            if (visible.width <= 0 || visible.height <= 0 || color[3] <= 0)
            {
                continue;
            }

            const bool focused = input.focused() == item.target;
            auto layout =
                ui_text::shape_text_box(*field, std::max(1.F, bounds.width), dpi_, focused);
            if (!layout.has_value())
            {
                continue;
            }

            auto& label = *layout.value_if();
            if (label.caret)
            {
                bounds.x -= std::max(0.F, label.caret->x + 1 - bounds.width);
                bounds.y -= std::max(0.F, label.caret->y + label.caret->height - bounds.height);
            }

            if (field->entry().value().empty() || field->options().disabled)
            {
                color[3] *= 0.6F;
            }

            placements_.push_back(
                {position, item.target, {labels_.size(), {bounds.x, bounds.y}, visible, color}});
            labels_.push_back(std::move(label));
        }
    }

    /// @brief Pack all active layers together and preserve popup ordering.
    std::shared_ptr<const ui_images::frame_payload> finish(ui::layout_rect viewport,
                                                           std::vector<ui::paint_quad> quads)
    {
        if (labels_.empty())
        {
            return std::make_shared<const ui_images::frame_payload>(viewport, std::move(quads));
        }

        const auto packed = ui_text::glyph_atlas::pack(labels_);
        if (!packed.has_value())
        {
            return {};
        }

        const auto& atlas = **packed.value_if();
        if (!update_pages(atlas))
        {
            return {};
        }

        for (auto it = placements_.rbegin(); it != placements_.rend(); ++it)
        {
            auto glyphs = ui_text::glyph_quads(atlas, it->label);
            if (!glyphs.has_value())
            {
                return {};
            }

            auto& output = *glyphs.value_if();
            for (auto& quad : output)
            {
                quad.target = it->target;
                quad.texture = pages_.entries()[quad.texture - 1].key;
            }

            const auto& layout = labels_[it->label.label];
            for (const auto& area : layout.selection)
            {
                output.push_back(rectangle(*it, area, {0.18F, 0.48F, 1, 0.38F}));
            }

            if (layout.caret)
            {
                output.push_back(rectangle(*it, *layout.caret, it->label.color));
            }

            quads.insert(quads.begin() + static_cast<std::ptrdiff_t>(it->position), output.begin(),
                         output.end());
        }

        return std::make_shared<const ui_images::frame_payload>(viewport, std::move(quads), pages_);
    }

  private:
    /// @brief A clipped, owner-independent glyph origin in one frame.
    struct placement
    {
        std::size_t position;       ///< Layer insertion boundary.
        ui::element_handle target;  ///< Live source generation.
        ui_text::paint_label label; ///< Geometry and authored tint.
    };

    /// @brief Solid selection and caret geometry follows the same clip as the glyphs.
    static ui::paint_quad rectangle(const placement& item, ui::layout_rect bounds,
                                    std::array<float, 4> color)
    {
        bounds.x += item.label.origin.x;
        bounds.y += item.label.origin.y;
        const ui::paint_vertex a{{bounds.x, bounds.y}, {}, color};
        const ui::paint_vertex b{{bounds.x + bounds.width, bounds.y}, {}, color};
        const ui::paint_vertex c{{bounds.x + bounds.width, bounds.y + bounds.height}, {}, color};
        const ui::paint_vertex d{{bounds.x, bounds.y + bounds.height}, {}, color};
        return {item.target, bounds, item.label.clip, 0, {a, b, c, a, c, d}};
    }

    /// @brief Reuse identical pages so asynchronous uploads can finish across frames.
    bool update_pages(const ui_text::glyph_atlas& atlas)
    {
        if (std::ranges::equal(atlas.pages(), pages_.entries(),
                               [](const auto& page, const auto& entry)
                               {
                                   return std::ranges::equal(page.rgba, entry.pixels->pixels);
                               }))
        {
            return true;
        }

        std::vector<std::shared_ptr<const renderer_content::image_data>> images;
        for (const auto& page : atlas.pages())
        {
            auto image = std::make_shared<renderer_content::image_data>();
            image->width = image->height = atlas.side();
            image->pixels.assign(page.rgba.begin(), page.rgba.end());
            images.push_back(std::move(image));
        }

        pages_ = ui_images::image_frame::generated(images);
        return pages_.entries().size() == images.size();
    }

    float dpi_ = 96;                           ///< Current monitor scale.
    std::vector<ui_text::text_layout> labels_; ///< Shaped glyphs this frame.
    std::vector<placement> placements_;        ///< Layer and field order.
    ui_images::image_frame pages_; ///< Immutable pixels retained by the render coordinator.
};
} // namespace atlas::application
