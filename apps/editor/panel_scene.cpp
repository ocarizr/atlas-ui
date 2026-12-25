/** @file @brief Construct Atlas chrome controls and assemble an immutable editor frame. */
#include "panel_scene.hpp"
#include "panel_preview.hpp"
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
            const auto slot = plan.palette->try_find(key);
            if (slot)
            {
                auto style = tree_.paint(node);
                style.color = *plan.palette->try_color(*slot);
                tree_.set_paint(node, style);
                colors_.emplace_back(node, *slot);
            }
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

    const auto captions = append_preview(*result, plan, preview, layout, paint);
    result->quads.insert(result->quads.end(), plan.inspector_preview.begin(),
                         plan.inspector_preview.end());
    const auto before = result->quads.size();
    const auto text = append_labels(*result, plan, captions, sinks);
    labels_ready_ = text.has_value();
    if (!text)
    {
        diagnostics::write(sinks, diagnostics::log_level::error, "editor.text",
                           "Could not publish the caption atlas");
        result->quads.resize(before);
        result->atlas = std::make_shared<const ui_text::glyph_atlas>();
        drag_advances_.clear();
        muted_labels_.clear();
    }

    text_begin_ = text.value_or(before);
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
    const auto slot = plan.palette->try_find("text");
    if (!slot)
    {
        return;
    }

    for (const auto rect :
         {ui::layout_rect{x, y, width, line}, ui::layout_rect{x, y + height - line, width, line},
          ui::layout_rect{x, y, line, height}, ui::layout_rect{x + width - line, y, line, height}})
    {
        const auto edge = make_element(tree_, root, {rect, *plan.palette->try_color(*slot), {}});
        auto appearance = tree_.paint(edge);
        appearance.layer = -1;
        tree_.set_paint(edge, appearance);
        colors_.emplace_back(edge, *slot);
    }
}

/// @brief Borrow the retained main/render handoff payload.
const std::shared_ptr<const editor_frame>& panel_scene::packet() const noexcept
{
    return packet_;
}
} // namespace atlas::editor
