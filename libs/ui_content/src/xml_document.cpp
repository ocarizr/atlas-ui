/** @file @brief Parse and save versioned viewport UI without opening files. */
#include "animation_document.hpp"
#include "document_validation.hpp"
#include "generation_xml.hpp"
#include "navigation_content.hpp"
#include "presentation_xml.hpp"
#include "xml_fields.hpp"
#include <atlas/diagnostics/services.hpp>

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
bool validate_entities(std::string_view bytes)
{
    while (!bytes.empty())
    {
        const auto ampersand = bytes.find_first_of("<&");
        if (ampersand == bytes.npos)
        {
            return true;
        }

        bytes.remove_prefix(ampersand);
        if (bytes.starts_with("<!--"))
        {
            const auto end = bytes.find("-->", 4);
            if (end == bytes.npos)
            {
                return false;
            }

            bytes.remove_prefix(end + 3);
        }
        else if (bytes.front() == '&')
        {
            const auto end = bytes.find(';', 1);
            if (end == bytes.npos || !valid_entity(bytes.substr(1, end - 1)))
            {
                return false;
            }

            bytes.remove_prefix(end + 1);
        }
        else
        {
            bytes.remove_prefix(1);
        }
    }

    return true;
}

/// @brief Identify the one supported root and reject processing instructions and DTDs.
std::optional<pugi::xml_node> root_of(const pugi::xml_document& xml)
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
            return {};
        }

        root = node;
    }

    if (!root)
    {
        return {};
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
bool widget_behavior_fields(pugi::xml_node node, widget_behavior& value, bool reading)
{
    detail::fields fields{node, reading};
    fields.reference("asset", value.script.source, assets::asset_type::script);
    fields.value("model", value.script.model, true);
    if (!fields.finish())
    {
        return false;
    }

    const auto serialize_route = [reading](pugi::xml_node element, widget_event_route& route)
    {
        detail::fields xml{element, reading};
        xml.value("model", route.model, true);
        xml.value("event", route.event, true);
        xml.value("handler", route.handler, true);
        return xml.finish() && detail::expect_empty(element);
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
                return false;
            }

            if (!serialize_route(child, value.events.emplace_back()))
            {
                return false;
            }
        }
    }
    else
    {
        for (auto& route : value.events)
        {
            if (!serialize_route(node.append_child("event-route"), route))
            {
                return false;
            }
        }
    }

    return true;
}

/// @brief Decode bounded child sections allowed by the declared format version.
bool read_sections(pugi::xml_node root, document& result, std::string_view version)
{
    for (auto node : root.children())
    {
        if (node.type() == pugi::node_comment)
        {
            continue;
        }

        const std::string_view name = node.name();
        if (node.type() == pugi::node_element &&
            (name == "entry-template" || name == "item-context"))
        {
            continue;
        }

        if (node.type() == pugi::node_element && name == "navigation-input" && !result.focus_input)
        {
            detail::fields xml{node, true};
            detail::navigation_input_fields(xml, result.focus_input.emplace());
            if (!xml.finish() || !detail::expect_empty(node))
            {
                return false;
            }
        }
        else if (node.type() == pugi::node_element && name == "model" &&
                 result.models.size() < detail::max_models)
        {
            detail::fields xml{node, true};
            model_fields(xml, result.models.emplace_back());
            if (!xml.finish() || !detail::expect_empty(node))
            {
                return false;
            }
        }
        else if (node.type() == pugi::node_element && name == "element" &&
                 result.elements.size() < detail::max_elements)
        {
            if (!detail::read_element(node, result.elements.emplace_back(),
                                      result.item_context ? &*result.item_context : nullptr))
            {
                return false;
            }
        }
        else if (node.type() == pugi::node_element && name == "widget-behavior" && !result.script &&
                 version >= "6")
        {
            if (!widget_behavior_fields(node, result.script.emplace(), true))
            {
                return false;
            }
        }
        else if (node.type() == pugi::node_element && name == "animation" && version == "8" &&
                 result.animations.size() < detail::max_animation_clips)
        {
            if (!detail::animation_xml(node, result.animations.emplace_back(), true))
            {
                return false;
            }
        }
        else
        {
            return false;
        }
    }

    return true;
}

/// @brief Enforce the version and per-document limits while converting the source.
std::optional<document> read_document(pugi::xml_node root)
{
    document result;
    const auto presentation = detail::read_presentation(root);
    if (!presentation)
    {
        return {};
    }

    result.presentation = *presentation;
    if (!detail::read_generation_document(root, result))
    {
        return {};
    }

    const std::string_view version = root.attribute("version").value();
    if (!read_sections(root, result, version))
    {
        return {};
    }

    if (detail::has_generation(result) && version < "3")
    {
        return {};
    }

    if (detail::has_virtual_generation(result) && version < "4")
    {
        return {};
    }

    if (detail::has_widget_instances(result) && version < "5")
    {
        return {};
    }

    if (version < "7" && detail::has_text_bindings(result))
    {
        return {};
    }

    if (!detail::validate(result))
    {
        return {};
    }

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
            failed = true;
            return;
        }

        bytes.append(static_cast<const char*>(data), size);
    }

    bool failed{};     ///< Output exceeded the same limit used by the reader.
    std::string bytes; ///< Owned canonical document output.
};
} // namespace

/// @brief Preserve strict entity and root handling for each authored document type.
std::optional<pugi::xml_node> detail::read_root(pugi::xml_document& xml, std::string_view source,
                                                std::size_t maximum)
{
    if (source.size() > maximum || mvvm::invalid_text_byte(source) || !validate_entities(source))
    {
        return {};
    }

    const auto parsed = xml.load_buffer(
        source.data(), source.size(), pugi::parse_full | pugi::parse_fragment, pugi::encoding_utf8);
    if (!parsed)
    {
        return {};
    }

    return root_of(xml);
}

/// @brief Attach source identity to syntax and document-local validation failures.
std::optional<document> parse_xml(xml_source source, const diagnostics::services& sinks)
{
    diagnostics::operation_measurement scope{sinks, {"ui.content.parse", "ui.content"}};
    pugi::xml_document xml;
    const auto root = detail::read_root(xml, source.bytes, detail::max_document_bytes);
    auto result =
        root && std::string_view{root->name()} == "ui" ? read_document(*root) : std::nullopt;
    if (source.diagnostic)
    {
        *source.diagnostic =
            result ? std::string{} : std::string{source.name} + ": invalid UI XML or descriptor";
    }

    if (!result)
    {
        scope.fail();
    }

    return result;
}

/// @brief Save authored order and normalized numeric representations.
std::string write_xml(const document& source, const diagnostics::services& sinks)
{
    diagnostics::operation_measurement scope{sinks, {"ui.content.save", "ui.content"}};
    if (!detail::validate(source))
    {
        scope.fail();
        return {};
    }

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

    if (!detail::write_generation_document(root, source))
    {
        scope.fail();
        return {};
    }

    if (source.focus_input)
    {
        auto value = *source.focus_input;
        detail::fields fields{root.append_child("navigation-input"), false};
        detail::navigation_input_fields(fields, value);
        if (!fields.finish())
        {
            scope.fail();
            return {};
        }
    }

    for (auto model : source.models)
    {
        detail::fields fields{root.append_child("model"), false};
        model_fields(fields, model);
        if (!fields.finish())
        {
            scope.fail();
            return {};
        }
    }

    if (source.script)
    {
        auto behavior = *source.script;
        if (!widget_behavior_fields(root.append_child("widget-behavior"), behavior, false))
        {
            scope.fail();
            return {};
        }
    }

    for (const auto& element : source.elements)
    {
        if (!detail::write_element(root.append_child("element"), element))
        {
            scope.fail();
            return {};
        }
    }

    for (auto animation : source.animations)
    {
        if (!detail::animation_xml(root.append_child("animation"), animation, false))
        {
            scope.fail();
            return {};
        }
    }

    bounded_writer writer;
    xml.save(writer, "  ", pugi::format_default, pugi::encoding_utf8);
    if (writer.failed)
    {
        scope.fail();
        return {};
    }

    return std::move(writer.bytes);
}
} // namespace atlas::ui_content
