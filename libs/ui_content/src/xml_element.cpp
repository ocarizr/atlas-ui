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
/// @brief A placement stores the exact typed widget asset ID.
void widget_fields(fields& xml, assets::asset_ref& widget)
{
    xml.reference("asset", widget, assets::asset_type::widget);
}

/// @brief Decode an attribute-only section into its own typed element metadata.
template <class T, class Codec> void read_section(pugi::xml_node node, T& target, Codec codec)
{
    fields xml{node, true};
    codec(xml, target);
    xml.finish();
    expect_empty(node);
}

/// @brief Encode one typed section using the same attribute schema as the reader.
template <class T, class Codec>
void write_section(pugi::xml_node node, const char* name, const T& source, Codec codec)
{
    auto data = source;
    fields xml{node.append_child(name), false};
    codec(xml, data);
}

/// @brief Read optional metadata that may appear at most once per element.
bool read_metadata(pugi::xml_node node, element& target)
{
    const std::string_view kind = node.name();
    if (kind == "generate")
    {
        read_section(node, target.generation.emplace(), generation_fields);
    }
    else if (kind == "widget")
    {
        read_section(node, target.widget.emplace(), widget_fields);
    }
    else if (kind == "drag-source")
    {
        read_section(node, target.drag_source.emplace(), drag_source_fields);
    }
    else if (kind == "drop-target")
    {
        read_section(node, target.drop_target.emplace(), drop_target_fields);
    }
    else if (kind == "accessibility")
    {
        read_section(node, target.accessible.emplace(), accessibility_fields);
    }
    else if (kind == "focus")
    {
        read_section(node, target.focus.emplace(), focus_fields);
    }
    else if (kind == "focus-scope")
    {
        read_section(node, target.focus_scope.emplace(), focus_scope_fields);
    }
    else if (kind == "grid")
    {
        read_grid(node, target);
    }
    else if (kind == "grid-slot")
    {
        read_section(node, target.grid.emplace(), grid_fields);
    }
    else if (kind == "layout")
    {
        read_section(node, target.layout, layout_fields);
    }
    else if (kind == "paint")
    {
        read_section(node, target, paint_fields);
    }
    else if (kind == "canvas-slot")
    {
        read_section(node, target.canvas.emplace(), canvas_fields);
    }
    else if (kind == "stack-slot")
    {
        read_section(node, target.stack.emplace(), stack_fields);
    }
    else if (kind == "horizontal-boundary")
    {
        read_section(node, target.horizontal.emplace(), boundary_fields);
    }
    else if (kind == "vertical-boundary")
    {
        read_section(node, target.vertical.emplace(), boundary_fields);
    }
    else if (kind == "scrollbar")
    {
        read_section(node, target.scrollbar.emplace(), scrollbar_fields);
    }
    else if (kind == "interaction")
    {
        read_section(node, target.interaction.emplace(), interaction_fields);
    }
    else
    {
        return false;
    }

    return true;
}
} // namespace

/// @brief Identify source line context via the caller's node wrapper.
void read_element(pugi::xml_node node, element& target, const item_context_definition* context)
{
    fields xml{node, true};
    element_fields(xml, target);
    xml.finish();
    std::set<std::string_view> sections;
    for (auto child : node.children())
    {
        if (child.type() == pugi::node_comment)
        {
            continue;
        }

        if (child.type() != pugi::node_element)
        {
            throw std::invalid_argument("Unexpected element content");
        }

        if (read_metadata(child, target))
        {
            if (!sections.insert(child.name()).second)
            {
                throw std::invalid_argument(std::string{"Duplicate UI section: "} + child.name());
            }
        }
        else
        {
            if (!read_item_binding(child, target, context))
            {
                read_binding(child, target);
            }
        }
    }
}

/// @brief Emit common sections in a fixed order and preserve descriptor declaration order.
void write_element(pugi::xml_node node, const element& source)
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
    if (source.generation)
    {
        write_section(node, "generate", *source.generation, generation_fields);
    }

    if (source.widget)
    {
        write_section(node, "widget", *source.widget, widget_fields);
    }

    write_item_bindings(node, source);
    if (const auto* grid = std::get_if<ui::grid_layout>(&source.panel))
    {
        write_grid(node, *grid);
    }

    if (source.drag_source)
    {
        write_section(node, "drag-source", *source.drag_source, drag_source_fields);
    }

    if (source.drop_target)
    {
        write_section(node, "drop-target", *source.drop_target, drop_target_fields);
    }

    if (source.accessible)
    {
        write_section(node, "accessibility", *source.accessible, accessibility_fields);
    }

    if (source.focus)
    {
        write_section(node, "focus", *source.focus, focus_fields);
    }

    if (source.focus_scope)
    {
        write_section(node, "focus-scope", *source.focus_scope, focus_scope_fields);
    }

    write_section(node, "layout", source.layout, layout_fields);
    attributes.paint = source.paint;
    attributes.visual = source.visual;
    attributes.texture = source.texture;
    attributes.material = source.material;
    attributes.color_key = source.color_key;
    attributes.material_color_key = source.material_color_key;
    fields paint{node.append_child("paint"), false};
    paint_fields(paint, attributes);
    if (source.canvas)
    {
        write_section(node, "canvas-slot", *source.canvas, canvas_fields);
    }

    if (source.stack)
    {
        write_section(node, "stack-slot", *source.stack, stack_fields);
    }

    if (source.grid)
    {
        write_section(node, "grid-slot", *source.grid, grid_fields);
    }

    if (source.horizontal)
    {
        write_section(node, "horizontal-boundary", *source.horizontal, boundary_fields);
    }

    if (source.vertical)
    {
        write_section(node, "vertical-boundary", *source.vertical, boundary_fields);
    }

    if (source.interaction)
    {
        write_section(node, "interaction", *source.interaction, interaction_fields);
    }

    if (source.scrollbar)
    {
        write_section(node, "scrollbar", *source.scrollbar, scrollbar_fields);
    }

    write_bindings(node, source);
}
} // namespace atlas::ui_content::detail
