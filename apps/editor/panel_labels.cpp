/** @file @brief Clip preview captions and shape preview, chrome and drag text into one atlas. */
#include "panel_preview.hpp"
#include "panel_scene.hpp"
#include <algorithm>
#include <cmath>
#include <utility>

namespace atlas::editor
{
/// @brief Use committed text from the same tree and layout as the preview.
void collect_captions(std::vector<preview_caption>& captions, const ui::element_tree& tree,
                      const ui::element_snapshot& source, const ui::layout_snapshot& geometry,
                      ui::layout_rect target, preview_transform transform,
                      const localized_preview_caption* translation)
{
    for (const auto& element : source.elements())
    {
        const auto* resolved =
            translation && translation->element == element.target ? &translation->value : nullptr;
        const auto* text = resolved ? &resolved->text : element.text.get();
        if (!text || text->empty())
        {
            continue;
        }

        const auto item = geometry.find(element.target);
        if (!item)
        {
            continue;
        }

        const auto bounds = transform(item->bounds);
        auto clip = ui::intersect_clip(bounds, target);
        float opacity = 1.F;
        std::optional<ui::rgba> foreground;
        for (auto node = element.target; node.generation; node = tree.parent(node))
        {
            const auto requested = tree.requested(node);
            const auto appearance = tree.paint(node);
            opacity *= requested.visible ? requested.opacity : 0.F;
            if (translation && !foreground && appearance.fill && !appearance.texture &&
                !appearance.material && appearance.color[3] == 1.F && requested.opacity == 1.F)
            {
                const auto& fill = appearance.color;
                const auto display_luminance = [](float channel)
                {
                    return channel <= 0.04045F ? channel / 12.92F
                                               : std::pow((channel + 0.055F) / 1.055F, 2.4F);
                };
                const auto luminance = 0.2126F * display_luminance(fill[0]) +
                                       0.7152F * display_luminance(fill[1]) +
                                       0.0722F * display_luminance(fill[2]);
                // Black and white meet at this display luminance.
                foreground = luminance > 0.179F ? ui::rgba{0, 0, 0, 1} : ui::rgba{1, 1, 1, 1};
            }

            if (appearance.clip || std::holds_alternative<ui::scroll_layout>(tree.panel(node)))
            {
                if (const auto ancestor = geometry.find(node))
                {
                    clip = ui::intersect_clip(clip, transform(ancestor->bounds));
                }
            }
        }

        if (opacity > 0.F && clip.width > 0.F && clip.height > 0.F)
        {
            captions.push_back(
                {*text, element.target, bounds, clip, 14.F * transform.scale, opacity,
                 resolved ? resolved->locale : "en-US",
                 resolved && resolved->direction == localization::text_direction::right_to_left,
                 foreground});
        }
    }
}

namespace
{
constexpr unsigned char first_hint_char = 32; ///< First printable ASCII character.
constexpr unsigned char last_hint_char = 126; ///< Last printable ASCII character.

/// @brief Reject the candidate frame instead of publishing partially shaped captions.
bool append_caption(std::vector<ui_text::text_layout>& labels, const ui_text::text_request& request,
                    const diagnostics::services& sinks)
{
    auto shape = ui_text::shape(request, sinks);
    if (const auto* error = shape.error_if())
    {
        diagnostics::write(sinks, diagnostics::log_level::error, "editor.text", error->operation);
        return false;
    }

    labels.push_back(std::move(*shape.value_if()));
    return true;
}

/// @brief Add bounded glyphs for drag feedback without rebuilding the active chrome atlas.
bool append_hint_glyphs(std::vector<ui_text::text_layout>& labels, std::vector<float>& advances,
                        float scale, const diagnostics::services& sinks)
{
    for (auto code = first_hint_char; code <= last_hint_char; ++code)
    {
        const auto value = static_cast<char>(code);
        if (!append_caption(labels,
                            {.text = {&value, 1}, .size = 14, .dpi = 96.F * scale, .wrap = false},
                            sinks))
        {
            return false;
        }

        advances.push_back(labels.back().size.width);
    }

    return true;
}

/// @brief Shape controls and preview captions into one indexed sequence.
bool shape_captions(std::vector<ui_text::text_layout>& labels, const panel_plan& plan,
                    std::span<const preview_caption> captions, float scale,
                    const diagnostics::services& sinks)
{
    for (const auto& item : plan.controls)
    {
        const auto caption = item.authored_caption ? std::string_view{*item.authored_caption}
                                                   : item.display_label.value_or(item.label);
        const auto label = item.icon.empty() ? std::string{caption}
                                             : std::string{item.icon} + "  " + std::string{caption};
        if (!append_caption(labels,
                            {.text = label,
                             .family = item.heading ? "Segoe UI Semibold" : "Segoe UI",
                             .locale = item.locale.empty() ? "en-US" : item.locale,
                             .size = item.heading ? 16.F : 14.F,
                             .width = std::max(1.f, item.bounds.width - 12),
                             .dpi = 96.f * scale,
                             .wrap = item.wrap,
                             .right_to_left = item.right_to_left,
                             .ellipsis = item.ellipsis},
                            sinks))
        {
            return false;
        }
    }

    for (const auto& caption : captions)
    {
        if (!append_caption(labels,
                            {.text = caption.text,
                             .locale = caption.locale,
                             .size = caption.size,
                             .width = std::max(1.F, caption.bounds.width),
                             .dpi = 96.F * scale,
                             .right_to_left = caption.right_to_left},
                            sinks))
        {
            return false;
        }
    }

    return true;
}
} // namespace

/// @brief Render preview and chrome labels in one atlas and return the chrome quad boundary.
std::optional<std::size_t> panel_scene::append_labels(editor_frame& packet, const panel_plan& plan,
                                                      std::span<const preview_caption> captions,
                                                      const diagnostics::services& sinks)
{
    drag_label_start_ = plan.controls.size() + captions.size();
    std::vector<ui_text::text_layout> labels;
    labels.reserve(plan.controls.size() + captions.size());
    if (!shape_captions(labels, plan, captions, scale_, sinks))
    {
        return std::nullopt;
    }

    if (plan.preview_selection.generation &&
        !append_hint_glyphs(labels, drag_advances_, scale_, sinks))
    {
        return std::nullopt;
    }

    auto candidate = ui_text::glyph_atlas::pack(labels, {}, sinks);
    if (!candidate.has_value())
    {
        return std::nullopt;
    }

    packet.atlas = std::move(*candidate.value_if());

    for (std::size_t index = 0; index < captions.size(); ++index)
    {
        const auto& caption = captions[index];
        auto color = caption.foreground.value_or(plan.palette ? chrome_color(*plan.palette, "text")
                                                              : ui::rgba{1, 1, 1, 1});
        color[3] *= caption.opacity;
        auto painted =
            ui_text::glyph_quads(*packet.atlas, {.label = plan.controls.size() + index,
                                                 .origin = {caption.bounds.x, caption.bounds.y},
                                                 .clip = caption.clip,
                                                 .color = color});
        if (!painted.has_value())
        {
            return std::nullopt;
        }

        auto& glyphs = *painted.value_if();
        for (auto& glyph : glyphs)
        {
            glyph.target = caption.target;
        }

        packet.quads.insert(packet.quads.end(), glyphs.begin(), glyphs.end());
    }

    const auto text_begin = packet.quads.size();
    for (std::size_t i = 0; i < plan.controls.size(); ++i)
    {
        const auto& bounds = plan.controls[i].bounds;
        const bool disabled = !plan.controls[i].enabled && plan.show_focus;
        const auto key = disabled ? "muted_text" : "text";
        const auto painted = ui_text::glyph_quads(
            *packet.atlas,
            {.label = i,
             .origin = {bounds.x + 6, bounds.y + 3},
             .clip = bounds,
             .color = plan.palette ? chrome_color(*plan.palette, key) : ui::rgba{1, 1, 1, 1}});
        if (!painted.has_value())
        {
            return std::nullopt;
        }

        const auto& glyphs = *painted.value_if();
        if (disabled)
        {
            muted_labels_.emplace_back(packet.quads.size() - text_begin, glyphs.size());
        }

        packet.quads.insert(packet.quads.end(), glyphs.begin(), glyphs.end());
    }

    return text_begin;
}

/// @brief Draw the candidate and policy at the status edge without changing any input target.
void panel_scene::append_drag_message(editor_frame& frame) const
{
    if (frame.drag_message.empty() || drag_advances_.empty() || !palette_ || !frame.drag)
    {
        return;
    }

    const auto viewport = frame.viewport;
    const auto box = ui::intersect_clip(
        {viewport.x + 8, viewport.y + viewport.height - 26, viewport.width - 16, 24}, viewport);
    if (box.width <= 12 || box.height <= 0)
    {
        return;
    }

    const auto foreground = chrome_color(*palette_, "text");
    const auto surface = chrome_color(*palette_, "surface");
    frame.quads.push_back(flat_quad(box, viewport, surface));
    auto x = box.x + 6;
    for (const auto value : frame.drag_message)
    {
        const auto code = static_cast<unsigned char>(value);
        const auto printable = code >= first_hint_char && code <= last_hint_char ? code : '?';
        const auto offset = static_cast<std::size_t>(printable - first_hint_char);
        const auto painted =
            ui_text::glyph_quads(*frame.atlas, {.label = drag_label_start_ + offset,
                                                .origin = {x, box.y + 3},
                                                .clip = box,
                                                .color = foreground});
        if (!painted.has_value())
        {
            return;
        }

        const auto& glyphs = *painted.value_if();
        frame.quads.insert(frame.quads.end(), glyphs.begin(), glyphs.end());
        x += drag_advances_[offset];
        if (x >= box.x + box.width)
        {
            break;
        }
    }
}
} // namespace atlas::editor
