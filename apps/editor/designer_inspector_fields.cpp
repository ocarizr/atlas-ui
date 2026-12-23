/** @file @brief Describe contextual Inspector fields and parse draft values into assignments. */
#include "designer_inspector_fields.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <tuple>
#include <type_traits>
#include <utility>

namespace atlas::editor::designer_inspector
{
/// @brief Authored values are independent of preview handles.
using element = ui_content::element;

namespace
{
/// @brief Parse the complete number before applying it to any selected element.
template <class Value, class Set> parsed_edit number(std::string_view input, Set set)
{
    Value result{};
    const auto parsed = std::from_chars(input.data(), input.data() + input.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != input.data() + input.size())
    {
        return "Enter a number in the displayed unit";
    }

    if constexpr (std::is_floating_point_v<Value>)
    {
        if (!std::isfinite(result))
        {
            return "Enter a finite number";
        }
    }

    return [set, result](element& node)
    {
        set(node, result);
    };
}

/// @brief Bind text editing to a typed numeric setter.
template <class Value, class Set>
field numeric(std::string name, std::string units, Value value, Set set)
{
    return {std::move(name), std::move(units), std::format("{}", value),
            [set](std::string_view input)
            {
                return number<Value>(input, set);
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
            [fixed, size](std::string_view input) -> parsed_edit
            {
                if (input == "auto")
                {
                    return [fixed, size](element& target)
                    {
                        target.requested.*fixed = false;
                        target.requested.*size = 0.F;
                    };
                }

                return number<float>(input,
                                     [fixed, size](element& target, float value)
                                     {
                                         target.requested.*fixed = true;
                                         target.requested.*size = value;
                                     });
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
                          [axis](std::string_view input) -> parsed_edit
                          {
                              if (input != "stretch" && input != "desired")
                              {
                                  return "Enter desired or stretch";
                              }

                              const auto sizing = input == "stretch" ? ui::canvas_sizing::stretch
                                                                     : ui::canvas_sizing::desired;
                              return [axis, sizing](element& target)
                              {
                                  (ensure(target.canvas).*axis).sizing = sizing;
                              };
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
                          [coordinate](std::string_view text) -> parsed_edit
                          {
                              if (text == "auto")
                              {
                                  return [](element& target)
                                  {
                                      ensure(target.grid).position.reset();
                                  };
                              }

                              return number<std::uint32_t>(
                                  text,
                                  [coordinate](element& target, std::uint32_t value)
                                  {
                                      ensure(ensure(target.grid).position).*coordinate = value;
                                  });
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
                          [axis, alignments](std::string_view value) -> parsed_edit
                          {
                              const auto match = std::ranges::find(alignments, value);
                              if (match == alignments.end())
                              {
                                  return "Enter stretch, start, center or end";
                              }

                              const auto alignment =
                                  static_cast<ui::layout_alignment>(match - alignments.begin());
                              return [axis, alignment](element& target)
                              {
                                  target.layout.*axis = alignment;
                              };
                          }});
    }
}
} // namespace

/// @brief Describe fields valid for the requested section and element.
std::vector<field> fields_for(const document_session& session, const element& node,
                              std::string_view section)
{
    std::vector<field> fields;
    if (section == "Identity")
    {
        for (const auto& [title, member] :
             std::array{std::pair{"Name", &element::name}, std::pair{"Caption", &element::caption}})
        {
            fields.push_back({title,
                              {},
                              node.*member,
                              [member](std::string_view value) -> parsed_edit
                              {
                                  return [member, text = std::string{value}](element& target)
                                  {
                                      target.*member = text;
                                  };
                              }});
        }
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
} // namespace atlas::editor::designer_inspector
