/** @file @brief Material descriptor invariants and canonical typed XML. */
#include "material_validation.hpp"
#include "xml_fields.hpp"
#include <atlas/diagnostics/services.hpp>
#include <bitset>

namespace atlas::ui_content
{
namespace
{
/// @brief Check identities in prepared descriptors using the same types as XML.
bool require_type(assets::asset_ref value, assets::asset_type type)
{
    if (value.type != type)
    {
        return false;
    }

    return assets::try_format_id(value.id).has_value();
}

/// @brief Only the textured ABI has a sampled image input.
bool validate_template(const material_template& entry)
{
    if (!ui::valid_material(entry.defaults))
    {
        return false;
    }

    if (entry.defaults.shader != 0 || entry.defaults.shader_source ||
        (entry.defaults.kind == ui::material_kind::texture) != entry.texture.has_value())
    {
        return false;
    }

    if (entry.texture)
    {
        if (!require_type(*entry.texture, assets::asset_type::texture))
        {
            return false;
        }
    }

    if (entry.shader)
    {
        if (!require_type(*entry.shader, assets::asset_type::shader))
        {
            return false;
        }
    }

    return true;
}

/// @brief Validate declarations before resolving the target template's stricter slot domains.
bool validate_instance(const material_instance& entry)
{
    if (!require_type(entry.source, assets::asset_type::material))
    {
        return false;
    }

    if (entry.texture)
    {
        if (!require_type(*entry.texture, assets::asset_type::texture))
        {
            return false;
        }
    }

    std::bitset<256> seen;
    for (const auto parameter : entry.parameters)
    {
        if (!(ui::valid_material_slot(ui::material_kind::shape, parameter.slot, parameter.value) ||
              ui::valid_material_slot(ui::material_kind::texture, parameter.slot, parameter.value)))
        {
            return false;
        }

        const auto slot = static_cast<unsigned>(parameter.slot);
        if (seen.test(slot))
        {
            return false;
        }

        seen.set(slot);
    }

    return true;
}

/// @brief Traverse the shared fixed slot order regardless of input declaration order.
void parameters(detail::fields& xml, std::vector<ui::material_override>& values)
{
    for (auto index = static_cast<unsigned>(ui::property::material_red);
         index <= static_cast<unsigned>(ui::property::material_union); ++index)
    {
        const auto slot = static_cast<ui::property>(index);
        const auto* name = ui::material_slot_name(slot);
        if (xml.reading())
        {
            const bool present = static_cast<bool>(xml.node().attribute(name));
            float value = 0;
            xml.value(name, value);
            if (present)
            {
                values.push_back({slot, value});
            }
        }
        else if (const auto found = std::ranges::find(values, slot, &ui::material_override::slot);
                 found != values.end())
        {
            xml.value(name, found->value);
        }
    }
}

/// @brief Encode program defaults through the exact same typed slots as sparse overrides.
void template_fields(detail::fields& xml, material_template& entry)
{
    if (xml.reading() && !xml.node().attribute("kind"))
    {
        xml.reject();
        return;
    }

    xml.choice("kind", entry.defaults.kind, std::array{"texture", "shape"});
    xml.reference("shader", entry.shader, assets::asset_type::shader);
    xml.reference("texture", entry.texture, assets::asset_type::texture);
    std::vector<ui::material_override> slots;
    if (!xml.reading())
    {
        ui::material_style builtin;
        for (auto index = static_cast<unsigned>(ui::property::material_red);
             index <= static_cast<unsigned>(ui::property::material_union); ++index)
        {
            const auto slot = static_cast<ui::property>(index);
            const auto value = *ui::try_material_value(entry.defaults, slot);
            if (value != *ui::try_material_value(builtin, slot))
            {
                slots.push_back({slot, value});
            }
        }
    }

    parameters(xml, slots);
    if (xml.reading())
    {
        auto resolved = ui::try_resolve_material(entry.defaults, slots);
        if (!resolved)
        {
            xml.reject();
            return;
        }

        entry.defaults = *resolved;
    }
}

/// @brief Keep source typing and explicitly authored replacements in both directions.
void instance_fields(detail::fields& xml, material_instance& entry)
{
    xml.reference("template", entry.source, assets::asset_type::material);
    xml.reference("texture", entry.texture, assets::asset_type::texture);
    parameters(xml, entry.parameters);
}

/// @brief Share the fixed template XML fields while retaining sparse assignment presence.
void edit_fields(detail::fields& xml, material_edit& entry)
{
    if (xml.reading() && !xml.node().attribute("kind"))
    {
        xml.reject();
        return;
    }

    xml.choice("kind", entry.kind, std::array{"texture", "shape"});
    xml.reference("shader", entry.shader, assets::asset_type::shader);
    xml.reference("texture", entry.texture, assets::asset_type::texture);
    parameters(xml, entry.parameters);
}

/// @brief Check draft invariants while leaving the required sampled input open for editing.
std::optional<bool> incomplete(const material_edit& entry)
{
    if (!ui::try_resolve_material({.kind = entry.kind}, entry.parameters))
    {
        return {};
    }

    if (entry.shader)
    {
        if (!require_type(*entry.shader, assets::asset_type::shader))
        {
            return {};
        }
    }

    if (entry.texture)
    {
        if (!require_type(*entry.texture, assets::asset_type::texture))
        {
            return {};
        }

        if (entry.kind != ui::material_kind::texture)
        {
            return {};
        }
    }

    return entry.kind == ui::material_kind::texture && !entry.texture;
}

/// @brief Collect canonical bounded XML without a filesystem dependency.
std::string serialize(const pugi::xml_document& xml)
{
    /// @brief Collect XML chunks into the caller-owned result.
    struct writer final : pugi::xml_writer
    {
        std::string bytes; ///< Owned UTF-8 result.

        void write(const void* data, std::size_t size) override
        {
            bytes.append(static_cast<const char*>(data), size);
        } ///< Append a serialized chunk.
    } result;

    xml.save(result, "  ", pugi::format_default, pugi::encoding_utf8);
    return std::move(result.bytes);
}
} // namespace

/// @brief Validate prepared or parsed descriptors consistently.
bool detail::validate_material_document(const material_document& source)
{
    if (const auto* entry = std::get_if<material_template>(&source))
    {
        return validate_template(*entry);
    }
    else
    {
        return validate_instance(std::get<material_instance>(source));
    }
}

/// @brief Accept exactly one versioned attribute-only material declaration.
std::optional<material_document> parse_material_xml(xml_source source,
                                                    const diagnostics::services& sinks)
{
    diagnostics::operation_measurement scope{sinks, {"ui.material.parse", "ui.content"}};
    pugi::xml_document xml;
    const auto node = detail::read_root(xml, source.bytes, detail::max_material_bytes);
    if (!node)
    {
        scope.fail();
        return {};
    }

    const auto root = *node;
    detail::fields fields{root, true};
    std::string version;
    fields.value("version", version, true);
    if (version != "1")
    {
        scope.fail();
        return {};
    }

    material_document result;
    const std::string_view kind = root.name();
    if (kind == "material-template")
    {
        template_fields(fields, std::get<material_template>(result));
    }
    else if (kind == "material-override")
    {
        instance_fields(fields, result.emplace<material_instance>());
    }
    else
    {
        scope.fail();
        return {};
    }

    if (!fields.finish())
    {
        scope.fail();
        return {};
    }

    if (!detail::expect_empty(root))
    {
        scope.fail();
        return {};
    }

    if (!detail::validate_material_document(result))
    {
        scope.fail();
        return {};
    }

    return result;
}

/// @brief Serialize the selected authoring form, preserving sparse override presence.
std::string write_material_xml(const material_document& source, const diagnostics::services& sinks)
{
    diagnostics::operation_measurement scope{sinks, {"ui.material.save", "ui.content"}};
    if (!detail::validate_material_document(source))
    {
        scope.fail();
        return {};
    }

    auto entry = source;
    pugi::xml_document xml;
    const bool templated = std::holds_alternative<material_template>(entry);
    auto root = xml.append_child(templated ? "material-template" : "material-override");
    root.append_attribute("version").set_value("1");
    detail::fields fields{root, false};
    if (auto* base = std::get_if<material_template>(&entry))
    {
        template_fields(fields, *base);
    }
    else
    {
        instance_fields(fields, std::get<material_instance>(entry));
    }

    if (!fields.finish())
    {
        scope.fail();
        return {};
    }

    return serialize(xml);
}

/// @brief Read the authoring-only draft or a sparse complete runtime template.
std::optional<material_edit> parse_material_edit_xml(xml_source source)
{
    pugi::xml_document xml;
    const auto node = detail::read_root(xml, source.bytes, detail::max_material_bytes);
    if (!node)
    {
        return {};
    }

    const auto root = *node;
    const std::string_view name = root.name();
    detail::fields fields{root, true};
    std::string version;
    fields.value("version", version, true);
    if (version != "1" || (name != "material-template" && name != "material-draft"))
    {
        return {};
    }

    material_edit result;
    edit_fields(fields, result);
    if (!fields.finish())
    {
        return {};
    }

    if (!detail::expect_empty(root))
    {
        return {};
    }

    if (incomplete(result) != (name == "material-draft"))
    {
        return {};
    }

    return result;
}

/// @brief Select the XML root based on whether the required inputs are assigned.
std::string write_material_edit_xml(const material_edit& source)
{
    auto entry = source;
    pugi::xml_document xml;
    const auto draft = incomplete(entry);
    if (!draft)
    {
        return {};
    }

    auto root = xml.append_child(*draft ? "material-draft" : "material-template");
    root.append_attribute("version").set_value("1");
    detail::fields fields{root, false};
    edit_fields(fields, entry);
    if (!fields.finish())
    {
        return {};
    }

    return serialize(xml);
}
} // namespace atlas::ui_content
