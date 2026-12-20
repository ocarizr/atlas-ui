/** @file @brief Atlas canvas controls, clipped runtime preview and shaped panel labels. */
#include "panel_scene.hpp"
#include <algorithm>
#include <utility>

namespace atlas::editor
{
namespace
{
/// @brief Use Atlas pointer capture and enqueue one command on a release inside the control.
class click_handler final : public ui::input_handler
{
  public:
    /// @brief Retain stable authored identity instead of a preview element handle.
    click_handler(control_action action, std::vector<control_action>& output,
                  std::function<bool(const ui::drag_event&)> accepts, std::optional<bool> splitter,
                  bool semantic_action)
        : action_{std::move(action)}, output_{output}, accepts_{std::move(accepts)},
          splitter_{splitter}, semantic_action_{semantic_action}
    {
    }

    /// @brief Release capture automatically through the existing input session.
    ui::event_response on_event(const ui::routed_event& event, ui::command_buffer&) override
    {
        if (event.kind == ui::event_kind::capture_lost ||
            event.kind == ui::event_kind::pointer_cancel)
        {
            pressed_ = false;
        }

        if (event.kind == ui::event_kind::drag_query && event.drag && accepts_)
        {
            return {.acceptance = accepts_(*event.drag) ? ui::drag_acceptance::accept
                                                        : ui::drag_acceptance::reject};
        }

        if (event.kind == ui::event_kind::activate ||
            (semantic_action_ && event.kind == ui::event_kind::action &&
             event.phase == ui::route_phase::target && event.action && event.action->action == 1))
        {
            if (action_.kind == control_kind::assets_shader_select)
            {
                output_.push_back({control_kind::assets_open, action_.target});
            }
            else
            {
                output_.push_back(action_);
            }

            return {.stop = true};
        }

        if (event.phase != ui::route_phase::target)
        {
            return {};
        }

        if (event.kind == ui::event_kind::pointer_down)
        {
            pressed_ = true;
            origin_ = event.position;
            return {.stop = true, .capture_pointer = true, .focus = true};
        }

        if (event.kind == ui::event_kind::pointer_up && std::exchange(pressed_, false))
        {
            if (splitter_)
            {
                auto resize = action_;
                resize.delta =
                    *splitter_ ? event.position.x - origin_.x : event.position.y - origin_.y;
                if (resize.delta != 0)
                {
                    output_.push_back(std::move(resize));
                }

                return {.stop = true};
            }

            if (event.local.x >= 0 && event.local.y >= 0 &&
                event.local.x < event.current_bounds.width &&
                event.local.y < event.current_bounds.height)
            {
                output_.push_back(action_);
                return {.stop = true};
            }
        }

        return {};
    }

  private:
    control_action action_;                              ///< Immutable click intent.
    std::vector<control_action>& output_;                ///< Owned by the panel scene.
    std::function<bool(const ui::drag_event&)> accepts_; ///< Pure editor transaction preflight.
    std::optional<bool> splitter_;                       ///< Pointer movement axis.
    bool semantic_action_;                               ///< Supports selection or toggling.
    ui::layout_point origin_{};                          ///< Splitter capture origin in DIPs.
    bool pressed_ = false;                               ///< Reset on every matching release.
};

/// @brief Materialize a logical rectangle as a normal Atlas canvas leaf.
ui::element_handle make_element(ui::element_tree& tree, ui::element_handle parent,
                                const control& item)
{
    const auto node = tree.create(parent);
    tree.set_panel(node, ui::leaf_layout{});
    ui::layout_style style;
    style.constraints.minimum = {item.bounds.width, item.bounds.height};
    style.constraints.maximum = style.constraints.minimum;
    tree.set_layout(node, style);
    ui::canvas_slot slot;
    slot.horizontal.offset_min = item.bounds.x;
    slot.vertical.offset_min = item.bounds.y;
    tree.set_canvas_slot(node, slot);
    ui::paint_style appearance;
    appearance.fill = item.color[3] > 0;
    appearance.color = item.color;
    appearance.layer = item.action.kind == control_kind::none ? 10 : 0;
    tree.set_paint(node, appearance);
    return node;
}

constexpr unsigned char first_hint_char = 32; ///< First printable ASCII character.
constexpr unsigned char last_hint_char = 126; ///< Last printable ASCII character.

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
                      ui::layout_rect target, float x = 0.F, float y = 0.F, float scale = 1.F,
                      const localized_preview_caption* translation = nullptr)
{
    const auto transform = [x, y, scale](ui::layout_rect bounds)
    {
        return ui::layout_rect{x + bounds.x * scale, y + bounds.y * scale, bounds.width * scale,
                               bounds.height * scale};
    };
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
                {*text, element.target, bounds, clip, 14.F * scale, opacity,
                 resolved ? resolved->locale : "en-US",
                 resolved && resolved->direction == localization::text_direction::right_to_left,
                 foreground});
        }
    }
}

/// @brief Add bounded glyphs for drag feedback without rebuilding the active chrome atlas.
void append_hint_glyphs(std::vector<ui_text::text_layout>& labels, std::vector<float>& advances,
                        float scale, const diagnostics::services& sinks)
{
    for (auto code = first_hint_char; code <= last_hint_char; ++code)
    {
        const auto value = static_cast<char>(code);
        auto layout = ui_text::shape(
            {.text = {&value, 1}, .size = 14, .dpi = 96.F * scale, .wrap = false}, sinks);
        advances.push_back(layout.size.width);
        labels.push_back(std::move(layout));
    }
}

/// @brief Render preview and chrome labels in one atlas and return the chrome quad boundary.
std::size_t append_labels(editor_frame& packet, const panel_plan& plan, float scale,
                          std::span<const preview_caption> captions,
                          const diagnostics::services& sinks, std::vector<float>& advances,
                          std::vector<std::pair<std::size_t, std::size_t>>& muted)
{
    std::vector<ui_text::text_layout> labels;
    labels.reserve(plan.controls.size() + captions.size());
    for (const auto& item : plan.controls)
    {
        const auto caption = item.authored_caption ? std::string_view{*item.authored_caption}
                                                   : item.display_label.value_or(item.label);
        const auto label = item.icon.empty() ? std::string{caption}
                                             : std::string{item.icon} + "  " + std::string{caption};
        labels.push_back(ui_text::shape({.text = label,
                                         .family = item.heading ? "Segoe UI Semibold" : "Segoe UI",
                                         .locale = item.locale.empty() ? "en-US" : item.locale,
                                         .size = item.heading ? 16.F : 14.F,
                                         .width = std::max(1.f, item.bounds.width - 12),
                                         .dpi = 96.f * scale,
                                         .wrap = item.wrap,
                                         .right_to_left = item.right_to_left,
                                         .ellipsis = item.ellipsis},
                                        sinks));
    }

    for (const auto& caption : captions)
    {
        labels.push_back(ui_text::shape({.text = caption.text,
                                         .locale = caption.locale,
                                         .size = caption.size,
                                         .width = std::max(1.F, caption.bounds.width),
                                         .dpi = 96.F * scale,
                                         .right_to_left = caption.right_to_left},
                                        sinks));
    }

    if (plan.preview_selection.generation)
    {
        append_hint_glyphs(labels, advances, scale, sinks);
    }

    packet.atlas =
        std::make_shared<const ui_text::glyph_atlas>(ui_text::glyph_atlas::pack(labels, {}, sinks));

    for (std::size_t index = 0; index < captions.size(); ++index)
    {
        const auto& caption = captions[index];
        auto color = caption.foreground.value_or(
            plan.palette ? plan.palette->color(plan.palette->find("text")) : ui::rgba{1, 1, 1, 1});
        color[3] *= caption.opacity;
        auto glyphs =
            ui_text::glyph_quads(*packet.atlas, {.label = plan.controls.size() + index,
                                                 .origin = {caption.bounds.x, caption.bounds.y},
                                                 .clip = caption.clip,
                                                 .color = color});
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
        const auto glyphs = ui_text::glyph_quads(
            *packet.atlas, {.label = i,
                            .origin = {bounds.x + 6, bounds.y + 3},
                            .clip = bounds,
                            .color = plan.palette ? plan.palette->color(plan.palette->find(key))
                                                  : ui::rgba{1, 1, 1, 1}});
        if (disabled)
        {
            muted.emplace_back(packet.quads.size() - text_begin, glyphs.size());
        }

        packet.quads.insert(packet.quads.end(), glyphs.begin(), glyphs.end());
    }

    return text_begin;
}

/// @brief Build one untextured logical rectangle for editor-only feedback.
ui::paint_quad flat_quad(ui::layout_rect bounds, ui::layout_rect clip, ui::rgba color)
{
    const ui::paint_vertex a{{bounds.x, bounds.y}, {}, color};
    const ui::paint_vertex b{{bounds.x + bounds.width, bounds.y}, {}, color};
    const ui::paint_vertex c{{bounds.x, bounds.y + bounds.height}, {}, color};
    const ui::paint_vertex d{{bounds.x + bounds.width, bounds.y + bounds.height}, {}, color};
    return {{}, bounds, clip, 0, {a, b, c, c, b, d}};
}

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
} // namespace

/// @brief Register chrome controls and retain their paint and input metadata.
void panel_scene::create_controls(const panel_plan& plan, ui::element_handle root)
{
    for (const auto& item : plan.controls)
    {
        const auto node = make_element(tree_, root, item);
        if (!stone_frames_.empty() && item.action.kind != control_kind::none && item.enabled &&
            item.color[3] > 0 && item.bounds.height >= 16 && !item.horizontal_splitter)
        {
            field_edges_.push_back(item.bounds);
        }

        if (plan.palette && item.color[3] > 0)
        {
            const auto key =
                item.color_key.empty()
                    ? (item.action.kind == control_kind::none || !item.enabled ? "surface"
                                                                               : "control")
                    : item.color_key;
            const auto slot = plan.palette->find(key);
            auto style = tree_.paint(node);
            style.color = plan.palette->color(slot);
            tree_.set_paint(node, style);
            colors_.emplace_back(node, slot);
        }

        if (item.action.kind != control_kind::none)
        {
            const bool tab = item.role == accessibility::role::tab;
            const bool checkbox = item.role == accessibility::role::checkbox;
            input_.bind(node,
                        std::make_shared<click_handler>(item.action, pending_, item.accepts,
                                                        item.horizontal_splitter, tab || checkbox),
                        {.enabled = item.enabled, .focusable = item.enabled});
            input_.configure_accessibility(node,
                                           {.role = item.action.kind == control_kind::drop_asset
                                                        ? accessibility::role::group
                                                        : item.role,
                                            .name = item.label,
                                            .description = item.help,
                                            .invoke_action = checkbox ? 1U : 0U,
                                            .select_action = tab ? 1U : 0U,
                                            .selected = item.selected,
                                            .checked = checkbox && item.selected});
            if (item.enabled)
            {
                focus_targets_.emplace_back(node, item.action);
            }
        }

        if (item.action.kind == control_kind::none && item.role == accessibility::role::text)
        {
            input_.configure_accessibility(node, {.role = item.role, .name = item.label});
        }

        if (item.source)
        {
            input_.configure_drag_source(node, *item.source);
        }

        if (item.destination)
        {
            input_.configure_drop_target(node, *item.destination);
            destinations_.emplace_back(node, item.action);
        }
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
    collect_captions(captions, tree, source, geometry, target, x, y, scale,
                     plan.localized_caption ? &*plan.localized_caption : nullptr);
    const auto transform = [x, y, scale](ui::layout_rect value)
    {
        return ui::layout_rect{x + value.x * scale, y + value.y * scale, value.width * scale,
                               value.height * scale};
    };
    for (auto quad : packet.quads())
    {
        quad.bounds = transform(quad.bounds);
        quad.clip = ui::intersect_clip(transform(quad.clip), target);
        for (auto& vertex : quad.vertices)
        {
            vertex.position = {x + vertex.position.x * scale, y + vertex.position.y * scale};
        }

        frame.quads.push_back(quad);
    }
}

/// @brief Build independent layout snapshots for authoring chrome and its preview.
panel_scene::panel_scene(const panel_plan& plan, ui::element_tree& preview,
                         ui::layout_rect viewport, float scale, ui::layout_engine& layout,
                         ui::paint_engine& paint, const diagnostics::services& sinks,
                         std::optional<control_action> focus)
    : initial_focus_{std::move(focus)},
      tree_{{.max_elements =
                 static_cast<std::uint32_t>(plan.controls.size() + (plan.show_focus ? 5 : 1))},
            {},
            sinks},
      input_{tree_, {.max_events = 4096}, {}, sinks}, scale_{scale}
{
    const auto root = tree_.create();
    palette_ = plan.palette;
    stone_frames_ = plan.stone_frames;
    tree_.set_panel(root, ui::canvas_layout{});
    create_controls(plan, root);
    draw_focus_outline(plan, root);

    input_.configure_navigation();
    input_.configure_keyboard_activation();

    tree_.set_viewport(viewport);
    source_ = tree_.snapshot();
    geometry_ = layout.calculate(source_);
    const auto chrome = paint.calculate(source_, geometry_);
    auto result = std::make_shared<editor_frame>();
    result->viewport = viewport;
    result->inspector_pixels = plan.inspector_pixels;
    result->document_pixels = plan.document_pixels;
    result->quads.assign(plan.shell.quads().begin(), plan.shell.quads().end());
    result->quads.insert(result->quads.end(), chrome.quads().begin(), chrome.quads().end());
    if (palette_)
    {
        append_stone_edges(*result, *palette_);
    }

    tool_begin_ = result->quads.size();
    std::vector<preview_caption> captions;
    if (plan.flow_preview)
    {
        result->quads.insert(result->quads.end(), plan.flow_preview->begin(),
                             plan.flow_preview->end());
    }
    else if (plan.tool)
    {
        tool_visible_ = true;
        result->quads.insert(result->quads.end(), plan.tool->quads().begin(),
                             plan.tool->quads().end());
    }
    else if (plan.fitted_preview)
    {
        append_fitted_preview(*result, plan, preview, layout, paint, captions);
    }
    else
    {
        const auto preview_geometry = layout.update(preview, plan.preview);
        const auto source = preview.snapshot();
        preview_paint_ = paint.calculate(source, preview_geometry);
        collect_captions(captions, preview, source, preview_geometry, plan.preview);
        result->quads.insert(result->quads.end(), preview_paint_.quads().begin(),
                             preview_paint_.quads().end());
        append_preview_outlines(*result, plan, preview_geometry);
    }

    for (auto index = tool_begin_; index < result->quads.size(); ++index)
    {
        auto& item = result->quads.at(index);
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

    result->quads.insert(result->quads.end(), plan.inspector_preview.begin(),
                         plan.inspector_preview.end());
    drag_label_start_ = plan.controls.size() + captions.size();
    text_begin_ =
        append_labels(*result, plan, scale_, captions, sinks, drag_advances_, muted_labels_);
    packet_ = std::move(result);
}

/// @brief Paint the retained logical focus action above the control surface.
void panel_scene::draw_focus_outline(const panel_plan& plan, ui::element_handle root)
{
    if (!plan.show_focus || !initial_focus_ || !plan.palette)
    {
        return;
    }

    const auto& focus = *initial_focus_;
    const auto target = std::ranges::find_if(plan.controls,
                                             [&](const auto& item)
                                             {
                                                 return item.enabled && item.action == focus;
                                             });
    constexpr auto line = 2.F;
    if (target == plan.controls.end() || target->bounds.width < line ||
        target->bounds.height < line)
    {
        return;
    }

    const auto [x, y, width, height] = target->bounds;
    const auto slot = plan.palette->find("text");
    for (const auto rect :
         {ui::layout_rect{x, y, width, line}, ui::layout_rect{x, y + height - line, width, line},
          ui::layout_rect{x, y, line, height}, ui::layout_rect{x + width - line, y, line, height}})
    {
        const auto edge = make_element(tree_, root, {rect, plan.palette->color(slot), {}});
        auto appearance = tree_.paint(edge);
        appearance.layer = -1;
        tree_.set_paint(edge, appearance);
        colors_.emplace_back(edge, slot);
    }
}

/// @brief Borrow the retained main/render handoff payload.
const std::shared_ptr<const editor_frame>& panel_scene::packet() const noexcept
{
    return packet_;
}

namespace
{
/// @brief Check the half-open logical rectangle used by preview painting.
bool contains(ui::layout_rect box, ui::layout_point point)
{
    return point.x >= box.x && point.x < box.x + box.width && point.y >= box.y &&
           point.y < box.y + box.height;
}

/// @brief Pick the transformed triangle using its oriented edges.
bool triangle_contains(ui::layout_point point, std::span<const ui::paint_vertex, 3> vertices)
{
    const auto cross = [point](ui::layout_point a, ui::layout_point b)
    {
        return (b.x - a.x) * (point.y - a.y) - (b.y - a.y) * (point.x - a.x);
    };
    const auto first = cross(vertices[0].position, vertices[1].position);
    const auto second = cross(vertices[1].position, vertices[2].position);
    const auto third = cross(vertices[2].position, vertices[0].position);
    return (first >= 0 && second >= 0 && third >= 0) || (first <= 0 && second <= 0 && third <= 0);
}
} // namespace

/// @brief Check the logical extent of the displayed preview.
bool panel_scene::in_preview(ui::layout_point point) const
{
    return contains(preview_paint_.viewport(), point);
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

    const auto foreground = palette_->color(palette_->find("text"));
    const auto surface = palette_->color(palette_->find("surface"));
    frame.quads.push_back(flat_quad(box, viewport, surface));
    auto x = box.x + 6;
    for (const auto value : frame.drag_message)
    {
        const auto code = static_cast<unsigned char>(value);
        const auto printable = code >= first_hint_char && code <= last_hint_char ? code : '?';
        const auto offset = static_cast<std::size_t>(printable - first_hint_char);
        const auto glyphs = ui_text::glyph_quads(*frame.atlas, {.label = drag_label_start_ + offset,
                                                                .origin = {x, box.y + 3},
                                                                .clip = box,
                                                                .color = foreground});
        frame.quads.insert(frame.quads.end(), glyphs.begin(), glyphs.end());
        x += drag_advances_[offset];
        if (x >= box.x + box.width)
        {
            break;
        }
    }
}

/// @brief Return the frontmost painted element covering the point.
ui::element_handle panel_scene::pick_preview(ui::layout_point point) const
{
    const auto quads = preview_paint_.quads();
    for (auto quad = quads.rbegin(); quad != quads.rend(); ++quad)
    {
        if (!contains(quad->clip, point) || !contains(quad->bounds, point))
        {
            continue;
        }

        const std::span vertices{quad->vertices};
        if (triangle_contains(point, vertices.first<3>()) ||
            triangle_contains(point, vertices.last<3>()))
        {
            return quad->target;
        }
    }

    return {};
}

/// @brief Dispatch a batch in order and execute actions only after leaving callbacks.
std::span<const ui::input_event> panel_scene::begin_input(std::span<const input::event> events)
{
    input_bridge_.clear();
    for (auto event : events)
    {
        if (event.device.kind == input::device_kind::pointer)
        {
            event.position.x /= scale_;
            event.position.y /= scale_;
            if (event.kind == input::event_kind::pointer_motion)
            {
                event.value.x /= scale_;
                event.value.y /= scale_;
            }
        }

        input_bridge_.on_input(event);
    }

    ui::validate_input_events(input_bridge_.values());
    input_.begin_frame(++frame_, source_, geometry_);
    input_.process({});
    if (initial_focus_)
    {
        const auto found =
            std::ranges::find_if(focus_targets_,
                                 [&](const auto& item)
                                 {
                                     return item.second.kind == initial_focus_->kind &&
                                            item.second.target == initial_focus_->target;
                                 });
        if (found != focus_targets_.end())
        {
            input_.focus(found->first);
        }

        initial_focus_.reset();
    }

    return input_bridge_.values();
}

/// @brief Rebuilds preserve keyboard intent without reusing a retired runtime identity.
std::optional<control_action> panel_scene::focused_action() const
{
    const auto target = input_.focused();
    const auto found = std::ranges::find(focus_targets_, target,
                                         [](const auto& item)
                                         {
                                             return item.first;
                                         });
    return found == focus_targets_.end() ? std::nullopt : std::optional{found->second};
}

/// @brief Seal only after all window drag callbacks and transactions have returned.
std::vector<control_action> panel_scene::finish_input()
{
    input_.tick();
    input_.late_tick();
    input_.end_frame();
    tree_.apply(tree_.commands().seal());
    return std::exchange(pending_, {});
}

/// @brief Standalone routing remains available for isolated panel tests.
std::vector<control_action> panel_scene::dispatch(std::span<const input::event> events)
{
    const auto packets = begin_input(events);
    input_.process_more(packets);
    return finish_input();
}

/// @brief Borrow the serial owner during root-orchestrated dispatch.
ui::input_session& panel_scene::input() noexcept
{
    return input_;
}

/// @brief Authored tool destinations are intentionally not mistaken for native editor controls.
control_action panel_scene::destination(ui::element_handle target) const
{
    const auto found = std::ranges::find_if(destinations_,
                                            [&](const auto& item)
                                            {
                                                return item.first == target;
                                            });
    return found == destinations_.end() ? control_action{} : found->second;
}
} // namespace atlas::editor
