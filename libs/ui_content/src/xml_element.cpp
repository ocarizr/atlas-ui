/** @file @brief Order-preserving XML element declarations. */
#include "accessibility_content.hpp"
#include "drag_content.hpp"
#include "generation_xml.hpp"
#include "navigation_content.hpp"
#include "xml_layout.hpp"
#include <set>

namespace atlas::ui_content::detail
{
namespace
{
/// @brief Absent attributes retain the shared text defaults.
void text_box_fields(fields& xml, text_box_definition& data)
{
    auto& options = data.options;
    auto& style = options.style;
    xml.value("value", options.value);
    xml.value("placeholder", options.placeholder);
    xml.value("multiline", options.multiline);
    xml.value("wrap", options.wrap);
    xml.value("read-only", options.read_only);
    xml.value("disabled", options.disabled);
    xml.value("family", style.family);
    xml.value("fallback", style.fallback);
    xml.reference("font", data.font, assets::asset_type::font);
    xml.value("size", style.size);
    xml.value("weight", style.weight);
    xml.value("italic", style.italic);
    xml.value("underline", style.underline);
    xml.value("strike", style.strike);
    xml.choice("alignment", style.alignment, std::array{"start", "center", "end"});
    xml.value("red", style.color[0]);
    xml.value("green", style.color[1]);
    xml.value("blue", style.color[2]);
    xml.value("alpha", style.color[3]);
}

/// @brief A placement stores the exact typed widget asset ID.
void widget_fields(fields& xml, assets::asset_ref& widget)
{
    xml.reference("asset", widget, assets::asset_type::widget);
}

/// @brief Decode an attribute-only section into its own typed element metadata.
template <class T, class Codec> bool read_section(pugi::xml_node node, T& target, Codec codec)
{
    fields xml{node, true};
    codec(xml, target);
    if (!xml.finish())
    {
        return false;
    }

    if (!expect_empty(node))
    {
        return false;
    }

    return true;
}

/// @brief Encode one typed section using the same attribute schema as the reader.
template <class T, class Codec>
bool write_section(pugi::xml_node node, const char* name, const T& source, Codec codec)
{
    auto data = source;
    fields xml{node.append_child(name), false};
    codec(xml, data);
    return xml.finish();
}

/// @brief Read optional metadata that may appear at most once per element.
bool read_metadata(pugi::xml_node node, element& target)
{
    const std::string_view kind = node.name();
    if (kind == "text-box")
    {
        return read_section(node, target.text_box.emplace(), text_box_fields);
    }

    if (kind == "generate")
    {
        return read_section(node, target.generation.emplace(), generation_fields);
    }

    if (kind == "widget")
    {
        return read_section(node, target.widget.emplace(), widget_fields);
    }

    if (kind == "drag-source")
    {
        return read_section(node, target.drag_source.emplace(), drag_source_fields);
    }

    if (kind == "drop-target")
    {
        return read_section(node, target.drop_target.emplace(), drop_target_fields);
    }

    if (kind == "accessibility")
    {
        return read_section(node, target.accessible.emplace(), accessibility_fields);
    }

    if (kind == "focus")
    {
        return read_section(node, target.focus.emplace(), focus_fields);
    }

    if (kind == "focus-scope")
    {
        return read_section(node, target.focus_scope.emplace(), focus_scope_fields);
    }

    if (kind == "grid")
    {
        return read_grid(node, target);
    }

    if (kind == "grid-slot")
    {
        return read_section(node, target.grid.emplace(), grid_fields);
    }

    if (kind == "layout")
    {
        return read_section(node, target.layout, layout_fields);
    }

    if (kind == "paint")
    {
        return read_section(node, target, paint_fields);
    }

    if (kind == "canvas-slot")
    {
        return read_section(node, target.canvas.emplace(), canvas_fields);
    }

    if (kind == "stack-slot")
    {
        return read_section(node, target.stack.emplace(), stack_fields);
    }

    if (kind == "horizontal-boundary")
    {
        return read_section(node, target.horizontal.emplace(), boundary_fields);
    }

    if (kind == "vertical-boundary")
    {
        return read_section(node, target.vertical.emplace(), boundary_fields);
    }

    if (kind == "scrollbar")
    {
        return read_section(node, target.scrollbar.emplace(), scrollbar_fields);
    }

    if (kind == "interaction")
    {
        return read_section(node, target.interaction.emplace(), interaction_fields);
    }

    return false;
}

/// @brief Preserve interaction, accessibility and focus ordering in serialized descriptors.
bool write_input_metadata(pugi::xml_node node, const element& source)
{
    if (source.drag_source &&
        !write_section(node, "drag-source", *source.drag_source, drag_source_fields))
    {
        return false;
    }

    if (source.drop_target &&
        !write_section(node, "drop-target", *source.drop_target, drop_target_fields))
    {
        return false;
    }

    if (source.accessible &&
        !write_section(node, "accessibility", *source.accessible, accessibility_fields))
    {
        return false;
    }

    if (source.focus && !write_section(node, "focus", *source.focus, focus_fields))
    {
        return false;
    }

    if (source.focus_scope &&
        !write_section(node, "focus-scope", *source.focus_scope, focus_scope_fields))
    {
        return false;
    }

    return true;
}

/// @brief Preserve authored slot and boundary order before emitting the event routes.
bool write_slot_metadata(pugi::xml_node node, const element& source)
{
    if (source.canvas && !write_section(node, "canvas-slot", *source.canvas, canvas_fields))
    {
        return false;
    }

    if (source.stack && !write_section(node, "stack-slot", *source.stack, stack_fields))
    {
        return false;
    }

    if (source.grid && !write_section(node, "grid-slot", *source.grid, grid_fields))
    {
        return false;
    }

    if (source.horizontal &&
        !write_section(node, "horizontal-boundary", *source.horizontal, boundary_fields))
    {
        return false;
    }

    if (source.vertical &&
        !write_section(node, "vertical-boundary", *source.vertical, boundary_fields))
    {
        return false;
    }

    if (source.interaction &&
        !write_section(node, "interaction", *source.interaction, interaction_fields))
    {
        return false;
    }

    if (source.scrollbar && !write_section(node, "scrollbar", *source.scrollbar, scrollbar_fields))
    {
        return false;
    }

    return true;
}
} // namespace

/// @brief Identify source line context via the caller's node wrapper.
bool read_element(pugi::xml_node node, element& target, const item_context_definition* context)
{
    fields xml{node, true};
    element_fields(xml, target);
    if (!xml.finish())
    {
        return false;
    }

    std::set<std::string_view> sections;
    for (auto child : node.children())
    {
        if (child.type() == pugi::node_comment)
        {
            continue;
        }

        if (child.type() != pugi::node_element)
        {
            return false;
        }

        if (read_metadata(child, target))
        {
            if (!sections.insert(child.name()).second)
            {
                return false;
            }
        }
        else
        {
            if (!read_item_binding(child, target, context))
            {
                if (!read_binding(child, target))
                {
                    return false;
                }
            }
        }
    }

    return true;
}

/// @brief Emit common sections in a fixed order and preserve descriptor declaration order.
bool write_element(pugi::xml_node node, const element& source)
{
    element attributes;
    attributes.id = source.id;
    attributes.caption = source.caption;
    attributes.name = source.name;
    attributes.parent = source.parent;
    attributes.decorative = source.decorative;
    attributes.panel = source.panel;
    attributes.requested = source.requested;
    fields xml{node, false};
    element_fields(xml, attributes);
    if (!xml.finish())
    {
        return false;
    }

    if (source.text_box && !write_section(node, "text-box", *source.text_box, text_box_fields))
    {
        return false;
    }

    if (source.generation)
    {
        if (!write_section(node, "generate", *source.generation, generation_fields))
        {
            return false;
        }
    }

    if (source.widget)
    {
        if (!write_section(node, "widget", *source.widget, widget_fields))
        {
            return false;
        }
    }

    if (!write_item_bindings(node, source))
    {
        return false;
    }

    if (const auto* grid = std::get_if<ui::grid_layout>(&source.panel))
    {
        if (!write_grid(node, *grid))
        {
            return false;
        }
    }

    if (!write_input_metadata(node, source))
    {
        return false;
    }

    if (!write_section(node, "layout", source.layout, layout_fields))
    {
        return false;
    }

    attributes.paint = source.paint;
    attributes.visual = source.visual;
    attributes.texture = source.texture;
    attributes.material = source.material;
    attributes.color_key = source.color_key;
    attributes.material_color_key = source.material_color_key;
    fields paint{node.append_child("paint"), false};
    paint_fields(paint, attributes);
    return paint.finish() && write_slot_metadata(node, source) && write_bindings(node, source);
}
} // namespace atlas::ui_content::detail
