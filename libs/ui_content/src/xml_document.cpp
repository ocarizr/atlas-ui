/** @file @brief Parse and save versioned viewport UI without opening files. */
#include "animation_document.hpp"
#include "document_validation.hpp"
#include "generation_xml.hpp"
#include "navigation_content.hpp"
#include "presentation_xml.hpp"
#include "xml_fields.hpp"
#include <atlas/diagnostics/instrumentation.hpp>

namespace atlas::ui_content
{
namespace
{
/// @brief Accept only XML 1.0 character references and the five built-in entities.
bool valid_entity(std::string_view name)
{
    if (name == "amp" || name == "lt" || name == "gt" || name == "quot" || name == "apos")
    {
        return true;
    }

    if (!name.starts_with('#'))
    {
        return false;
    }

    name.remove_prefix(1);
    const bool hexadecimal = name.starts_with('x');
    if (hexadecimal)
    {
        name.remove_prefix(1);
    }

    std::uint32_t value{};
    const auto parsed =
        std::from_chars(name.data(), name.data() + name.size(), value, hexadecimal ? 16 : 10);
    return parsed.ec == std::errc{} && parsed.ptr == name.data() + name.size() &&
           (value == 9 || value == 10 || value == 13 || (value >= 0x20 && value <= 0xD7FF) ||
            (value >= 0xE000 && value <= 0xFFFD) || (value >= 0x10000 && value <= 0x10FFFF));
}

/// @brief Reject invalid escapes before the parser can truncate a decoded attribute at NUL.
void validate_entities(std::string_view bytes)
{
    while (!bytes.empty())
    {
        const auto ampersand = bytes.find_first_of("<&");
        if (ampersand == bytes.npos)
        {
            return;
        }

        bytes.remove_prefix(ampersand);
        if (bytes.starts_with("<!--"))
        {
            const auto end = bytes.find("-->", 4);
            if (end == bytes.npos)
            {
                throw std::invalid_argument("Unterminated UI XML comment");
            }

            bytes.remove_prefix(end + 3);
        }
        else if (bytes.front() == '&')
        {
            const auto end = bytes.find(';', 1);
            if (end == bytes.npos || !valid_entity(bytes.substr(1, end - 1)))
            {
                throw std::invalid_argument("Invalid UI XML entity");
            }

            bytes.remove_prefix(end + 1);
        }
        else
        {
            bytes.remove_prefix(1);
        }
    }
}

/// @brief Identify the one supported root and reject processing instructions and DTDs.
pugi::xml_node root_of(const pugi::xml_document& xml)
{
    pugi::xml_node root;
    for (auto node : xml.children())
    {
        if (node.type() == pugi::node_comment ||
            (node.type() == pugi::node_declaration && node == xml.first_child()))
        {
            continue;
        }

        if (root || node.type() != pugi::node_element)
        {
            throw std::invalid_argument("Expected a single XML document root");
        }

        root = node;
    }

    if (!root)
    {
        throw std::invalid_argument("Missing XML document root");
    }

    return root;
}

/// @brief Encode or decode an independently named instance of a ViewModel definition.
void model_fields(detail::fields& xml, model_context& model)
{
    xml.value("name", model.name, true);
    xml.reference("asset", model.source, assets::asset_type::view_model);
}

/// @brief Use the same strict fields in both directions for the widget-level behavior contract.
void widget_behavior_fields(pugi::xml_node node, widget_behavior& value, bool reading)
{
    detail::fields fields{node, reading};
    fields.reference("asset", value.script.source, assets::asset_type::script);
    fields.value("model", value.script.model, true);
    fields.finish();
    const auto serialize_route = [reading](pugi::xml_node element, widget_event_route& route)
    {
        detail::fields xml{element, reading};
        xml.value("model", route.model, true);
        xml.value("event", route.event, true);
        xml.value("handler", route.handler, true);
        xml.finish();
        detail::expect_empty(element);
    };

    if (reading)
    {
        for (const auto child : node.children())
        {
            if (child.type() == pugi::node_comment)
            {
                continue;
            }

            if (child.type() != pugi::node_element ||
                std::string_view{child.name()} != "event-route" || value.events.size() == 64)
            {
                throw std::invalid_argument("Invalid widget Event route or limit exceeded");
            }

            serialize_route(child, value.events.emplace_back());
        }
    }
    else
    {
        for (auto& route : value.events)
        {
            serialize_route(node.append_child("event-route"), route);
        }
    }
}

/// @brief Enforce the version and per-document limits while converting the source.
document read_document(pugi::xml_node root)
{
    document result;
    result.presentation = detail::read_presentation(root);
    detail::read_generation_document(root, result);
    for (auto node : root.children())
    {
        if (node.type() == pugi::node_comment)
        {
            continue;
        }

        try
        {
            const std::string_view name = node.name();
            if (node.type() == pugi::node_element &&
                (name == "entry-template" || name == "item-context"))
            {
                continue;
            }

            if (node.type() == pugi::node_element && name == "navigation-input" &&
                !result.focus_input)
            {
                detail::fields xml{node, true};
                detail::navigation_input_fields(xml, result.focus_input.emplace());
                xml.finish();
                detail::expect_empty(node);
            }
            else if (node.type() == pugi::node_element && name == "model" &&
                     result.models.size() < detail::max_models)
            {
                detail::fields xml{node, true};
                model_fields(xml, result.models.emplace_back());
                xml.finish();
                detail::expect_empty(node);
            }
            else if (node.type() == pugi::node_element && name == "element" &&
                     result.elements.size() < detail::max_elements)
            {
                detail::read_element(node, result.elements.emplace_back(),
                                     result.item_context ? &*result.item_context : nullptr);
            }
            else if (node.type() == pugi::node_element && name == "widget-behavior" &&
                     !result.script && std::string_view{root.attribute("version").value()} >= "6")
            {
                widget_behavior_fields(node, result.script.emplace(), true);
            }
            else if (node.type() == pugi::node_element && name == "animation" &&
                     std::string_view{root.attribute("version").value()} == "8" &&
                     result.animations.size() < detail::max_animation_clips)
            {
                detail::animation_xml(node, result.animations.emplace_back(), true);
            }
            else
            {
                throw std::invalid_argument("Unexpected UI declaration or document limit exceeded");
            }
        }
        catch (const std::invalid_argument& error)
        {
            throw std::invalid_argument("UI declaration at byte " +
                                        std::to_string(node.offset_debug()) + ": " + error.what());
        }
    }

    const std::string_view version = root.attribute("version").value();
    if (detail::has_generation(result) && version < "3")
    {
        throw std::invalid_argument("generation descriptors require UI XML version 3");
    }

    if (detail::has_virtual_generation(result) && version < "4")
    {
        throw std::invalid_argument("virtual generation requires UI XML version 4");
    }

    if (detail::has_widget_instances(result) && version < "5")
    {
        throw std::invalid_argument("widget instance placements require UI XML version 5");
    }

    if (version < "7" && detail::has_text_bindings(result))
    {
        throw std::invalid_argument("text bindings require UI XML version 7");
    }

    detail::validate(result);
    return result;
}

/// @brief Stream canonical UTF-8 into a bounded output without touching persistent storage.
class bounded_writer final : public pugi::xml_writer
{
  public:
    /// @brief Refuse any write that would exceed the reader's own byte limit.
    void write(const void* data, std::size_t size) override
    {
        if (size > detail::max_document_bytes - bytes.size())
        {
            throw std::overflow_error("UI XML output limit exceeded");
        }

        bytes.append(static_cast<const char*>(data), size);
    }

    std::string bytes; ///< Owned canonical document output.
};
} // namespace

/// @brief Preserve strict entity and root handling for each authored document type.
pugi::xml_node detail::read_root(pugi::xml_document& xml, std::string_view source,
                                 std::size_t maximum)
{
    mvvm::validate_text(source, maximum);
    validate_entities(source);
    const auto parsed = xml.load_buffer(
        source.data(), source.size(), pugi::parse_full | pugi::parse_fragment, pugi::encoding_utf8);
    if (!parsed)
    {
        throw std::invalid_argument("XML byte " + std::to_string(parsed.offset) + ": " +
                                    parsed.description());
    }

    return root_of(xml);
}

/// @brief Attach source identity to syntax and document-local validation failures.
document parse_xml(xml_source source, const diagnostics::services& sinks)
{
    const diagnostics::operation_scope scope{sinks, {"ui.content.parse", "ui.content"}};
    try
    {
        pugi::xml_document xml;
        const auto root = detail::read_root(xml, source.bytes, detail::max_document_bytes);
        if (std::string_view{root.name()} != "ui")
        {
            throw std::invalid_argument("Expected UI document root");
        }

        return read_document(root);
    }
    catch (const std::invalid_argument& error)
    {
        throw std::invalid_argument(std::string{source.name} + ": " + error.what());
    }
    catch (const std::overflow_error& error)
    {
        throw std::invalid_argument(std::string{source.name} + ": " + error.what());
    }
}

/// @brief Save authored order and normalized numeric representations.
std::string write_xml(const document& source, const diagnostics::services& sinks)
{
    const diagnostics::operation_scope scope{sinks, {"ui.content.save", "ui.content"}};
    detail::validate(source);
    pugi::xml_document xml;
    auto root = xml.append_child("ui");
    detail::write_presentation(root, source.presentation);
    const bool widgets = detail::has_widget_instances(source);
    const bool text = detail::has_text_bindings(source);
    if (!source.animations.empty() || text || source.script || widgets ||
        detail::has_generation(source))
    {
        root.attribute("version").set_value(!source.animations.empty()               ? "8"
                                            : text                                   ? "7"
                                            : source.script                          ? "6"
                                            : widgets                                ? "5"
                                            : detail::has_virtual_generation(source) ? "4"
                                                                                     : "3");
        if (!root.attribute("kind"))
        {
            root.append_attribute("kind").set_value("ui");
        }
    }

    detail::write_generation_document(root, source);
    if (source.focus_input)
    {
        auto value = *source.focus_input;
        detail::fields fields{root.append_child("navigation-input"), false};
        detail::navigation_input_fields(fields, value);
    }

    for (auto model : source.models)
    {
        detail::fields fields{root.append_child("model"), false};
        model_fields(fields, model);
    }

    if (source.script)
    {
        auto behavior = *source.script;
        widget_behavior_fields(root.append_child("widget-behavior"), behavior, false);
    }

    for (const auto& element : source.elements)
    {
        detail::write_element(root.append_child("element"), element);
    }

    for (auto animation : source.animations)
    {
        detail::animation_xml(root.append_child("animation"), animation, false);
    }

    bounded_writer writer;
    xml.save(writer, "  ", pugi::format_default, pugi::encoding_utf8);
    return std::move(writer.bytes);
}
} // namespace atlas::ui_content
