/** @file @brief Bounded authoring/recovery XML without runtime topology requirements. */
#include "xml_fields.hpp"

namespace atlas::editor_flow
{
namespace
{
/// @brief Check declarations before retaining another record from untrusted XML.
template <class T, class Codec>
bool read(pugi::xml_node node, std::vector<T>& output, std::size_t maximum, Codec codec)
{
    if (output.size() >= maximum)
    {
        return {};
    }

    detail::fields fields{node, true};
    codec(fields, output.emplace_back());
    if (!fields.finish())
    {
        return {};
    }

    if constexpr (!std::is_same_v<T, ui_content::flow_transition>)
    {
        if (!detail::empty(node))
        {
            return {};
        }
    }

    return true;
}

/// @brief Copy only each record being serialized, leaving immutable session snapshots untouched.
template <class T, class Codec>
bool write(pugi::xml_node root, const char* name, const std::vector<T>& source, Codec codec)
{
    for (const auto& record : source)
    {
        auto copy = record;
        detail::fields fields{root.append_child(name), false};
        codec(fields, copy);
        if (!fields.finish())
        {
            return false;
        }
    }

    return true;
}

/// @brief Reject DTDs, processing instructions, text and multiple roots before reading
/// declarations.
pugi::xml_node root(pugi::xml_document& tree, ui_content::xml_source source)
{
    if (!detail::validate_draft_text(source.bytes, detail::max_bytes))
    {
        return {};
    }

    if (!tree.load_buffer(source.bytes.data(), source.bytes.size(),
                          pugi::parse_full | pugi::parse_fragment, pugi::encoding_utf8))
    {
        return {};
    }

    std::size_t elements = 0;
    for (const auto node : tree.children())
    {
        if (node.type() == pugi::node_element)
        {
            ++elements;
        }
        else if (node.type() != pugi::node_declaration && node.type() != pugi::node_comment)
        {
            return {};
        }
    }

    const auto result = tree.document_element();
    if (elements != 1 || std::string_view{result.name()} != "flow-authoring")
    {
        return {};
    }

    return result;
}
} // namespace

/// @brief Draft syntax is strict while unresolved graph references remain available for editing.
std::optional<document> read_xml(ui_content::xml_source source)
{
    pugi::xml_document tree;
    const auto node = root(tree, source);
    detail::fields header{node, true};
    document result;
    unsigned version = 0;
    header.value("version", version);
    header.value("id", result.id);
    if (!header.finish() || (version != 1 && version != 2))
    {
        return {};
    }

    bool selected = false;
    for (const auto child : node.children())
    {
        if (child.type() == pugi::node_comment)
        {
            continue;
        }

        if (child.type() != pugi::node_element)
        {
            return {};
        }

        const std::string_view name = child.name();
        if (name == "region")
        {
            if (!read(child, result.graph.regions, 64, detail::region_fields))
            {
                return {};
            }
        }
        else if (name == "screen")
        {
            if (!read(child, result.graph.screens, 256, detail::screen_fields))
            {
                return {};
            }
        }
        else if (name == "transition")
        {
            if (!read(child, result.graph.transitions, 1024, detail::transition_fields))
            {
                return {};
            }
        }
        else if (name == "parameter")
        {
            if (!read(child, result.graph.parameters, 64, detail::parameter_fields))
            {
                return {};
            }
        }
        else if (name == "layout")
        {
            if (!read(child, result.layout, 1344, detail::layout_fields))
            {
                return {};
            }
        }
        else if (name == "conditions" && version == 2 && result.conditions.size() < 1024)
        {
            auto group = detail::read_conditions(child);
            if (!group)
            {
                return std::nullopt;
            }

            result.conditions.push_back(std::move(*group));
        }
        else if (name == "selection" && !selected)
        {
            detail::fields fields{child, true};
            detail::reference_fields(fields, result.selection);
            if (!fields.finish() || !detail::empty(child))
            {
                return {};
            }

            selected = true;
        }
        else
        {
            return {};
        }
    }

    if (!validate(result))
    {
        return {};
    }

    return result;
}

/// @brief Source and recovery files use the same complete versioned snapshot representation.
std::string write_xml(const document& source)
{
    if (!validate(source))
    {
        return {};
    }

    pugi::xml_document tree;
    auto node = tree.append_child("flow-authoring");
    if (!node.append_attribute("version").set_value(source.conditions.empty() ? 1 : 2))
    {
        return {};
    }

    if (!node.append_attribute("id").set_value(source.id.c_str()))
    {
        return {};
    }

    if (!write(node, "region", source.graph.regions, detail::region_fields))
    {
        return {};
    }

    if (!write(node, "screen", source.graph.screens, detail::screen_fields))
    {
        return {};
    }

    if (!write(node, "parameter", source.graph.parameters, detail::parameter_fields))
    {
        return {};
    }

    if (!write(node, "transition", source.graph.transitions, detail::transition_fields))
    {
        return {};
    }

    if (!write(node, "layout", source.layout, detail::layout_fields))
    {
        return {};
    }

    for (const auto& entry : source.conditions)
    {
        if (!detail::write_conditions(node, entry))
        {
            return {};
        }
    }

    auto selection = source.selection;
    detail::fields selected{node.append_child("selection"), false};
    detail::reference_fields(selected, selection);
    if (!selected.finish())
    {
        return {};
    }

    detail::writer output;
    tree.save(output, "  ");
    if (!output.valid)
    {
        return {};
    }

    return std::move(output.bytes);
}
} // namespace atlas::editor_flow
