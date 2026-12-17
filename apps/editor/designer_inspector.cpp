/** @file @brief Contextual authored fields and validated text draft transactions. */
#include "designer_authoring.hpp"
#include "editor_text_field.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <tuple>

namespace atlas::editor
{
namespace
{
/// @brief Authored values are independent of preview handles.
using element = ui_content::element;
/// @brief Fallback control color before theme resolution.
constexpr std::array<float, 4> background{0.14F, 0.21F, 0.30F, 1};
/// @brief Transparent color for informational labels.
constexpr std::array<float, 4> clear{0, 0, 0, 0};
/// @brief Stable groups of available authored fields.
constexpr std::array sections{"Identity",         "Parent slot", "Layout",
                              "Visual transform", "Appearance",  "Interaction"};

/// @brief Text representation of one typed property.
struct field
{
    /// @brief Stable field name and user-facing label.
    std::string name;
    /// @brief Display unit for numeric values.
    std::string units;
    /// @brief Canonical text shown for a single value.
    std::string value;
    /// @brief Apply parsed input to a private candidate.
    std::function<void(element&, std::string_view)> set;
    /// @brief Whether the selected elements have differing values.
    bool mixed = false;
};

/// @brief Resolve the primary authored selection.
const element& selected_element(const document_session& session)
{
    return *std::ranges::find(session.document().elements, session.selected(), &element::id);
}

/// @brief Parse the whole input and reject nonfinite numbers.
template <class Value> Value number(std::string_view input)
{
    Value result{};
    const auto parsed = std::from_chars(input.data(), input.data() + input.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != input.data() + input.size())
    {
        throw std::invalid_argument("Enter a number in the displayed unit");
    }

    if constexpr (std::is_floating_point_v<Value>)
    {
        if (!std::isfinite(result))
        {
            throw std::invalid_argument("Enter a finite number");
        }
    }

    return result;
}

/// @brief Bind text editing to a typed numeric setter.
template <class Value, class Set>
field numeric(std::string name, std::string units, Value value, Set set)
{
    return {std::move(name), std::move(units), std::format("{}", value),
            [set](element& node, std::string_view input)
            {
                set(node, number<Value>(input));
            }};
}

/// @brief Create sparse authored metadata on the first explicit edit.
template <class Value> Value& ensure(std::optional<Value>& value)
{
    return value ? *value : value.emplace();
}

/// @brief Preserve the distinction between automatic and explicit dimensions.
field size_field(const element& node, bool width)
{
    const auto fixed =
        width ? &ui::requested_properties::width_fixed : &ui::requested_properties::height_fixed;
    const auto size = width ? &ui::requested_properties::width : &ui::requested_properties::height;
    return {width ? "Width" : "Height", "dp",
            node.requested.*fixed ? std::format("{}", node.requested.*size) : "auto",
            [fixed, size](element& target, std::string_view input)
            {
                target.requested.*fixed = input != "auto";
                target.requested.*size = input == "auto" ? 0.F : number<float>(input);
            }};
}

/// @brief Expose each Canvas axis that is free of a sibling constraint.
void canvas_fields(std::vector<field>& fields, const element& node)
{
    const auto slot = node.canvas.value_or(ui::canvas_slot{});
    for (const bool horizontal : {true, false})
    {
        if (horizontal ? node.horizontal.has_value() : node.vertical.has_value())
        {
            continue;
        }

        const auto axis = horizontal ? &ui::canvas_slot::horizontal : &ui::canvas_slot::vertical;
        const auto prefix = horizontal ? "X " : "Y ";
        for (const auto& [name, member] :
             std::array{std::pair{"anchor min", &ui::canvas_axis::anchor_min},
                        std::pair{"anchor max", &ui::canvas_axis::anchor_max},
                        std::pair{"pivot", &ui::canvas_axis::pivot},
                        std::pair{"offset min", &ui::canvas_axis::offset_min},
                        std::pair{"offset max", &ui::canvas_axis::offset_max}})
        {
            fields.push_back(numeric(std::string{prefix} + name,
                                     std::string_view{name}.starts_with("offset") ? "dp" : "0–1",
                                     (slot.*axis).*member,
                                     [axis, member](element& target, float value)
                                     {
                                         (ensure(target.canvas).*axis).*member = value;
                                     }));
        }

        fields.push_back({std::string{prefix} + "size policy",
                          {},
                          (slot.*axis).sizing == ui::canvas_sizing::stretch ? "stretch" : "desired",
                          [axis](element& target, std::string_view input)
                          {
                              if (input != "stretch" && input != "desired")
                              {
                                  throw std::invalid_argument("Enter desired or stretch");
                              }

                              (ensure(target.canvas).*axis).sizing =
                                  input == "stretch" ? ui::canvas_sizing::stretch
                                                     : ui::canvas_sizing::desired;
                          }});
    }
}

/// @brief Expose sparse cell coordinates and span values.
void grid_fields(std::vector<field>& fields, const element& node)
{
    const auto grid = node.grid.value_or(ui::grid_slot{});
    for (const bool row : {true, false})
    {
        const auto coordinate = row ? &ui::grid_cell::row : &ui::grid_cell::column;
        const auto span = row ? &ui::grid_slot::row_span : &ui::grid_slot::column_span;
        fields.push_back({row ? "Row" : "Column", "0-based",
                          grid.position ? std::format("{}", (*grid.position).*coordinate) : "auto",
                          [coordinate](element& target, std::string_view text)
                          {
                              auto& position = ensure(target.grid).position;
                              if (text == "auto")
                              {
                                  position.reset();
                              }
                              else
                              {
                                  ensure(position).*coordinate = number<std::uint32_t>(text);
                              }
                          }});
        fields.push_back(numeric(row ? "Row span" : "Column span", "tracks", grid.*span,
                                 [span](element& target, std::uint32_t value)
                                 {
                                     ensure(target.grid).*span = value;
                                 }));
    }
}

/// @brief Build fields owned by the selected node’s parent layout.
void slot_fields(std::vector<field>& fields, const element& node, const ui::panel_layout& parent)
{
    if (std::holds_alternative<ui::canvas_layout>(parent))
    {
        canvas_fields(fields, node);
    }

    if (std::holds_alternative<ui::grid_layout>(parent))
    {
        grid_fields(fields, node);
    }

    if (std::holds_alternative<ui::vertical_layout>(parent) ||
        std::holds_alternative<ui::horizontal_layout>(parent))
    {
        const auto stack = node.stack.value_or(ui::stack_slot{});
        fields.push_back(numeric("Order", {}, stack.order,
                                 [](element& target, std::int32_t value)
                                 {
                                     ensure(target.stack).order = value;
                                 }));
        for (const auto& [title, member] : std::array{std::pair{"Grow", &ui::stack_slot::grow},
                                                      std::pair{"Shrink", &ui::stack_slot::shrink}})
        {
            fields.push_back(numeric(title, "weight", stack.*member,
                                     [member](element& target, float value)
                                     {
                                         ensure(target.stack).*member = value;
                                     }));
        }
    }

    for (const auto& [title, member] :
         std::array{std::pair{"Margin left", &ui::layout_insets::left},
                    std::pair{"Margin top", &ui::layout_insets::top},
                    std::pair{"Margin right", &ui::layout_insets::right},
                    std::pair{"Margin bottom", &ui::layout_insets::bottom}})
    {
        fields.push_back(numeric(title, "dp", node.layout.margin.*member,
                                 [member](element& target, float value)
                                 {
                                     target.layout.margin.*member = value;
                                 }));
    }

    constexpr std::array alignments{"stretch", "start", "center", "end"};
    for (const bool horizontal : {true, false})
    {
        const auto axis = horizontal ? &ui::layout_style::horizontal : &ui::layout_style::vertical;
        fields.push_back({horizontal ? "Horizontal alignment" : "Vertical alignment",
                          {},
                          alignments.at(static_cast<std::size_t>(node.layout.*axis)),
                          [axis, alignments](element& target, std::string_view value)
                          {
                              const auto match = std::ranges::find(alignments, value);
                              if (match == alignments.end())
                              {
                                  throw std::invalid_argument(
                                      "Enter stretch, start, center or end");
                              }

                              target.layout.*axis =
                                  static_cast<ui::layout_alignment>(match - alignments.begin());
                          }});
    }
}

/// @brief Describe fields valid for the requested section and element.
std::vector<field> fields_for(const document_session& session, const element& node,
                              std::string_view section)
{
    std::vector<field> fields;
    if (section == "Identity")
    {
        fields.push_back({"Name",
                          {},
                          node.name,
                          [](element& target, std::string_view value)
                          {
                              target.name = value;
                          }});
        fields.push_back({"Caption",
                          {},
                          node.caption,
                          [](element& target, std::string_view value)
                          {
                              target.caption = value;
                          }});
    }
    else if (section == "Parent slot" && !node.parent.empty())
    {
        const auto& elements = session.document().elements;
        slot_fields(fields, node, std::ranges::find(elements, node.parent, &element::id)->panel);
    }
    else if (section == "Layout")
    {
        fields.push_back(size_field(node, true));
        fields.push_back(size_field(node, false));
    }
    else if (section == "Appearance")
    {
        fields.push_back(numeric("Opacity", "0–1", node.requested.opacity,
                                 [](element& target, float value)
                                 {
                                     target.requested.opacity = value;
                                 }));
    }
    else if (section == "Visual transform")
    {
        for (const auto& [title, unit, property] :
             std::array{std::tuple{"Translation", "dp", &ui::paint_style::translation},
                        std::tuple{"Scale", "factor", &ui::paint_style::scale}})
        {
            for (const bool horizontal : {true, false})
            {
                const auto axis = horizontal ? &ui::layout_point::x : &ui::layout_point::y;
                fields.push_back(numeric(std::string{title} + (horizontal ? " X" : " Y"), unit,
                                         (node.paint.*property).*axis,
                                         [property, axis](element& target, float value)
                                         {
                                             (target.paint.*property).*axis = value;
                                         }));
            }
        }

        fields.push_back(numeric("Rotation", "deg", node.paint.rotation,
                                 [](element& target, float value)
                                 {
                                     target.paint.rotation = value;
                                 }));
        for (const bool horizontal : {true, false})
        {
            const auto axis = horizontal ? &ui::layout_point::x : &ui::layout_point::y;
            fields.push_back(numeric(horizontal ? "Origin X" : "Origin Y", "0–1",
                                     node.visual.origin.*axis,
                                     [axis](element& target, float value)
                                     {
                                         target.visual.origin.*axis = value;
                                     }));
        }
    }

    return fields;
}

/// @brief Intersect field availability and identify differing selected values.
std::vector<field> common_fields(const document_session& session, std::string_view section,
                                 std::span<const std::string> selected_ids)
{
    auto fields = fields_for(session, selected_element(session), section);
    for (const auto& id : selected_ids)
    {
        const auto& elements = session.document().elements;
        const auto node = std::ranges::find(elements, id, &element::id);
        if (node == elements.end())
        {
            return {};
        }

        const auto other = fields_for(session, *node, section);
        std::erase_if(fields,
                      [&](const auto& value)
                      {
                          return std::ranges::find(other, value.name, &field::name) == other.end();
                      });
        for (auto& value : fields)
        {
            const auto matching = std::ranges::find(other, value.name, &field::name);
            value.mixed |= value.value != matching->value;
        }
    }

    return fields;
}

/// @brief Build an Inspector command with a stable logical target.
control& button(panel_plan& plan, ui::layout_rect bounds, std::string label, std::string target)
{
    return plan.controls.emplace_back(bounds, background, std::move(label),
                                      control_action{control_kind::designer, std::move(target)});
}

/// @brief Offer one-element actions in the applicable section.
void inspector_actions(panel_plan& plan, ui::layout_rect row, const element& node,
                       std::string_view section)
{
    const auto x = row.x;
    const auto width = row.width;
    auto y = row.y;

    if (section == "Identity")
    {
        button(plan, {x, y, width, 23}, "Wrap with container", "wrap");
        y += 25;
        if (!node.parent.empty())
        {
            button(plan, {x, y, width, 23}, "Duplicate selection", "duplicate");
            y += 25;
            plan.controls.emplace_back(ui::layout_rect{x, y, width, 23}, background,
                                       "Remove subtree", control_action{control_kind::remove, {}});
            y += 25;
        }

        if (std::holds_alternative<ui::overlay_layout>(node.panel))
        {
            if (node.widget)
            {
                plan.controls.emplace_back(
                    ui::layout_rect{x, y, width, 23}, background, "Open widget source",
                    control_action{control_kind::assets_open, assets::format_id(node.widget->id)});
            }
            else
            {
                button(plan, {x, y, width, 23}, "Migrate Overlay layers", "normalize");
            }
        }
    }
    else if (section == "Layout")
    {
        plan.controls.emplace_back(ui::layout_rect{x, y, width, 23}, background,
                                   node.requested.visible ? "Visible" : "Hidden",
                                   control_action{control_kind::toggle_visible, {}});
    }
    else if (section == "Appearance")
    {
        auto& target = plan.controls.emplace_back(
            ui::layout_rect{x, y, width, 23}, background, "Drop texture or material",
            control_action{control_kind::drop_asset, node.id});
        target.destination = ui::drop_target_options{{"atlas.asset"}, ui::drag_operations::copy};
        if (node.material)
        {
            plan.controls.emplace_back(
                ui::layout_rect{x, y + 25, width, 23}, background, "Edit shared material",
                control_action{control_kind::assets_select, assets::format_id(node.material->id)});
        }
    }
    else if (section == "Interaction")
    {
        button(plan, {x, y, width, 23}, node.interaction ? "Remove input behavior" : "Enable input",
               "interaction");
    }
}
} // namespace

/// @brief Draw fields and derived context within the Inspector dock.
void designer_authoring::append_inspector(panel_plan& plan, ui::layout_rect bounds,
                                          const document_session& session,
                                          std::optional<ui::layout_geometry> resolved)
{
    if (bounds.width < 148 || bounds.height < 160)
    {
        return;
    }

    const auto& node = selected_element(session);
    const auto x = bounds.x + 8;
    auto y = bounds.y + 32;
    const auto width = bounds.width - 16;
    plan.controls.emplace_back(
        ui::layout_rect{x, y, width, 23}, clear,
        (node.name.empty() ? node.id : node.name) + " [" +
            (node.widget ? "Widget" : element_type_names.at(node.panel.index())) + "]");
    y += 25;
    if (binding_property_)
    {
        append_binding_picker(plan, {x, y, width, bounds.y + bounds.height - y - 8.F}, session);
        return;
    }

    for (std::size_t i = 0; i < sections.size(); ++i)
    {
        constexpr std::array short_names{"Name", "Slot", "Layout", "Transform", "Paint", "Input"};
        const auto row = i / 3;
        const auto w = (width - 8) / 3;
        auto& tab = button(
            plan,
            {x + static_cast<float>(i % 3) * (w + 4), y + static_cast<float>(row) * 25, w, 23},
            sections[i], std::string{"section:"} + sections[i]);
        tab.enabled = i != 1 || !node.parent.empty();
        tab.color_key = section_ == sections[i] ? "accent" : "control";
        tab.display_label = short_names[i];
    }

    y += 52;
    append_fields(plan, {x, y, width, bounds.y + bounds.height - y}, session,
                  bounds.height >= 310.F ? resolved : std::nullopt);
}

/// @brief Arrange typed property rows and their adjacent binding actions.
void designer_authoring::append_fields(panel_plan& plan, ui::layout_rect bounds,
                                       const document_session& session,
                                       std::optional<ui::layout_geometry> resolved)
{
    const auto x = bounds.x;
    const auto width = bounds.width;
    auto y = bounds.y;
    const auto& node = selected_element(session);
    auto fields = common_fields(session, section_, selected_ids_);
    if (section_ == "Parent slot" && !node.parent.empty())
    {
        const auto parent =
            std::ranges::find(session.document().elements, node.parent, &element::id);
        auto context = std::string{"Parent slot: "} + element_type_names.at(parent->panel.index());
        if (node.paint.layer != 0)
        {
            context += std::format(" | Legacy layer {}", node.paint.layer);
        }

        plan.controls.emplace_back(ui::layout_rect{x, y, width, 23}, clear, std::move(context));
        y += 25;
    }

    if (section_ == "Layout" && resolved && selected_ids_.empty())
    {
        const auto [left, top, w, h] = resolved->bounds;
        plan.controls.emplace_back(
            ui::layout_rect{x, y, width, 23}, clear,
            std::format("Resolved viewport bounds {:.0f}, {:.0f}, {:.0f}, {:.0f} dp", left, top,
                        left + w, top + h));
        y += 25;
    }

    const auto limit = bounds.y + bounds.height - 88;
    const auto available = static_cast<std::size_t>(std::max(0.F, (limit - y) / 25));
    inspector_offset_ =
        std::min(inspector_offset_, fields.size() - std::min(available, fields.size()));
    const auto end = std::min(inspector_offset_ + available, fields.size());
    for (auto i = inspector_offset_; i < end; ++i)
    {
        const auto& field = fields[i];
        const auto label =
            field.name + (field.units.empty() ? "" : " (" + field.units + ")") + ": ";
        const auto value = editing_ == field.name ? editor_field_caption(draft_)
                           : field.mixed          ? "Mixed"
                                                  : field.value;
        const auto property = bindable(field.name);
        const auto* route = property ? bound(node, *property) : nullptr;
        const bool offer = property && selected_ids_.empty() && !node.widget;
        auto& item = button(plan, {x, y, offer ? width - 56.F : width, 23}, label + value,
                            "field:" + field.name);
        item.enabled = !route;
        item.help = route ? "Authored literal retained while the property is bound"
                          : "Enter to commit. Escape to cancel.";
        if (offer)
        {
            button(plan, {x + width - 52.F, y, 52.F, 23}, route ? "Bound" : "Bind",
                   "bind:" + field.name);
        }

        y += 25;
    }

    if (inspector_offset_ > 0 || end < fields.size())
    {
        if (inspector_offset_ > 0)
        {
            button(plan, {x, y, width / 2 - 2, 23}, "Earlier fields", "less");
        }

        if (end < fields.size())
        {
            button(plan, {x + width / 2 + 2, y, width / 2 - 2, 23}, "More fields", "more");
        }

        return;
    }

    if (selected_ids_.empty())
    {
        if (section_ == "Layout" && !node.widget)
        {
            append_visibility(plan, {x, y, width, 23.F}, node);
            return;
        }

        inspector_actions(plan, {x, y, width, 23}, node, section_);
    }
}

/// @brief Keep visibility's authored literal beside the bound state.
void designer_authoring::append_visibility(panel_plan& plan, ui::layout_rect row,
                                           const ui_content::element& node)
{
    const auto* route = bound(node, ui::property::visible);
    if (route)
    {
        auto& literal = button(plan, {row.x, row.y, row.width - 56.F, 23},
                               node.requested.visible ? "Visible" : "Hidden", "literal");
        literal.enabled = false;
    }
    else
    {
        plan.controls.emplace_back(ui::layout_rect{row.x, row.y, row.width - 56.F, 23}, background,
                                   node.requested.visible ? "Visible" : "Hidden",
                                   control_action{control_kind::toggle_visible, {}});
    }

    button(plan, {row.x + row.width - 52.F, row.y, 52.F, 23}, route ? "Bound" : "Bind",
           "bind:Visible");
}

/// @brief Bind a draft to the current primary selection and revision.
void designer_authoring::begin_field(const document_session& session, std::string_view name)
{
    if (const auto property = bindable(name);
        property && bound(selected_element(session), *property))
    {
        return;
    }

    const auto fields = common_fields(session, section_, selected_ids_);
    if (const auto found = std::ranges::find(fields, name, &field::name); found != fields.end())
    {
        draft_.begin(found->mixed ? "" : found->value);
        editing_ = name;
        edit_target_ = session.selected();
        edit_revision_ = session.revision_id();
        draft_.select_all();
    }
}

/// @brief Apply validated input as one transaction across selected elements.
void designer_authoring::commit_field(document_session& session, std::string& status)
{
    if (session.selected() != edit_target_ || session.revision_id() != edit_revision_)
    {
        status = "Selection changed while editing";
        return;
    }

    if (editing_ == "preview-value")
    {
        commit_preview_value(session, status);
        return;
    }

    const auto fields = common_fields(session, section_, selected_ids_);
    const auto found = std::ranges::find(fields, editing_, &field::name);
    if (found == fields.end() || (!found->mixed && found->value == draft_.value()))
    {
        return;
    }

    try
    {
        auto ids = selected_ids_;
        ids.push_back(edit_target_);
        const auto saved = session.edit_elements(ids,
                                                 [&](auto& target)
                                                 {
                                                     found->set(target, draft_.value());
                                                 });
        status = saved ? "" : "Value rejected by the current layout";
    }
    catch (const std::invalid_argument& error)
    {
        status = error.what();
    }
}
} // namespace atlas::editor
