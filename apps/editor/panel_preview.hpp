/** @file @brief Shared geometry and caption snapshots for panel preview composition. */
#pragma once
#include "panels.hpp"

namespace atlas::editor
{
/// @brief Map preview layout, glyph bounds and painted vertices into the same logical dock.
struct preview_transform
{
    float x = 0.F;     ///< Horizontal offset in DIPs.
    float y = 0.F;     ///< Vertical offset in DIPs.
    float scale = 1.F; ///< Uniform scale of the authored canvas.

    /// @brief Apply the dock transform to a painted vertex.
    ui::layout_point operator()(ui::layout_point point) const
    {
        return {x + point.x * scale, y + point.y * scale};
    }

    /// @brief Scale the extent about the transformed top left corner.
    ui::layout_rect operator()(ui::layout_rect bounds) const
    {
        const auto origin = (*this)(ui::layout_point{bounds.x, bounds.y});
        return {origin.x, origin.y, bounds.width * scale, bounds.height * scale};
    }
};

/// @brief Snapshot label and clip for authored preview text.
struct preview_caption
{
    std::string text;                     ///< UTF-8 caption copied from the runtime tree.
    ui::element_handle target;            ///< Runtime element that supplied the caption.
    ui::layout_rect bounds;               ///< Arranged element in editor coordinates.
    ui::layout_rect clip;                 ///< Intersection of the element and inherited clips.
    float size;                           ///< Font size fitted to the preview scale.
    float opacity;                        ///< Combined element and ancestor opacity.
    std::string locale = "en-US";         ///< Locale used for shaping and fallback font selection.
    bool right_to_left = false;           ///< Paragraph direction of the resolved value.
    std::optional<ui::rgba> foreground{}; ///< Context sample against a known project fill.
};

/// @brief Use committed text from the same tree and layout as the preview.
void collect_captions(std::vector<preview_caption>& captions, const ui::element_tree& tree,
                      const ui::element_snapshot& source, const ui::layout_snapshot& geometry,
                      ui::layout_rect target, preview_transform transform = {},
                      const localized_preview_caption* translation = nullptr);

/// @brief Build one untextured logical rectangle for editor-only feedback.
ui::paint_quad flat_quad(ui::layout_rect bounds, ui::layout_rect clip, ui::rgba color);
} // namespace atlas::editor
