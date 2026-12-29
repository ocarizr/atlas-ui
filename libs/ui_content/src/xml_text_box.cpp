/** @file @brief Strict editable leaf and nested rich formatting schema. */
#include "xml_text_box.hpp"
#include <atlas/ui_content/text_style.hpp>
#include <sstream>

namespace atlas::ui_content::detail
{
namespace
{
/// @brief Map XML attribute presence to the shared override bits.
using binding = text_style_binding;

/// @brief Record presence on input and omit inherited values on output.
bool present(fields& xml, const char* name, std::uint32_t* mask, std::uint32_t bit)
{
    if (!mask)
    {
        return true;
    }

    if (xml.reading() && xml.node().attribute(name))
    {
        *mask |= bit;
    }

    return xml.reading() || (*mask & bit);
}

/// @brief Each override inherits absent attributes from the field.
void inline_fields(fields& xml, ui::text_box_style& style, std::uint32_t* mask)
{
    const auto attribute = [&](const char* name, auto& value, std::uint32_t bit)
    {
        xml.optional(name, value, present(xml, name, mask, bit));
    };
    attribute("family", style.family, binding::family);
    attribute("fallback", style.fallback, binding::fallback);
    attribute("size", style.size, binding::size);
    attribute("weight", style.weight, binding::weight);
    attribute("italic", style.italic, binding::italic);
    attribute("underline", style.underline, binding::underline);
    attribute("strike", style.strike, binding::strike);
    attribute("red", style.color[0], binding::red);
    attribute("green", style.color[1], binding::green);
    attribute("blue", style.color[2], binding::blue);
    attribute("alpha", style.color[3], binding::alpha);
}

/// @brief Alignment applies to the entire field or paragraph.
void alignment(fields& xml, ui::paragraph_alignment& value, std::uint32_t* mask)
{
    if (present(xml, "alignment", mask, binding::alignment))
    {
        xml.choice("alignment", value, std::array{"start", "center", "end"});
    }
}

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
    xml.reference("font", data.font, assets::asset_type::font);
    std::optional<assets::asset_ref> source;
    if (data.preset)
    {
        source = data.preset->source;
    }

    xml.reference("preset", source, assets::asset_type::text_style);
    if (source && xml.reading())
    {
        data.preset.emplace().source = *source;
    }

    auto* mask = data.preset ? &data.preset->field : nullptr;
    alignment(xml, style.alignment, mask);
    inline_fields(xml, style, mask);
}

/// @brief Require explicit byte offsets even for the first run.
void run_fields(fields& xml, ui::text_run& run, std::uint32_t* mask)
{
    xml.value("start", run.start, true);
    xml.value("length", run.length, true);
    inline_fields(xml, run.style, mask);
}

/// @brief Paragraph order is document order.
void paragraph_fields(fields& xml, ui::paragraph_style& style, std::uint32_t* mask)
{
    alignment(xml, style.alignment, mask);
    xml.value("spacing", style.spacing);
}
} // namespace

/// @brief Preserve strict attribute-only plain fields.
bool read_text_box(pugi::xml_node node, text_box_definition& data, bool rich)
{
    fields xml{node, true};
    text_box_fields(xml, data);
    if (!xml.finish())
    {
        return false;
    }

    if (!rich)
    {
        return expect_empty(node);
    }

    auto& format = data.options.rich.emplace();
    for (auto child : node.children())
    {
        if (child.type() == pugi::node_comment)
        {
            continue;
        }

        if (child.type() != pugi::node_element || !expect_empty(child))
        {
            return false;
        }

        fields attributes{child, true};
        const std::string_view name = child.name();
        if (name == "run" && format.runs.size() < 4096)
        {
            auto& run = format.runs.emplace_back();
            run.style = data.options.style;
            run_fields(attributes, run, data.preset ? &data.preset->runs.emplace_back() : nullptr);
        }
        else if (name == "paragraph" && format.paragraphs.size() < 4097)
        {
            auto& paragraph = format.paragraphs.emplace_back();
            paragraph.alignment = data.options.style.alignment;
            paragraph_fields(attributes, paragraph,
                             data.preset ? &data.preset->paragraphs.emplace_back() : nullptr);
        }
        else
        {
            return false;
        }

        if (!attributes.finish())
        {
            return false;
        }
    }

    return true;
}

/// @brief Emit canonical runs first, followed by the ordered paragraph table.
bool write_text_box(pugi::xml_node parent, const text_box_definition& source)
{
    auto data = source;
    auto& rich = data.options.rich;
    auto node = parent.append_child(rich ? "rich-text-box" : "text-box");
    fields xml{node, false};
    text_box_fields(xml, data);
    if (!xml.finish())
    {
        return false;
    }

    if (rich)
    {
        for (std::size_t i = 0; i < rich->runs.size(); ++i)
        {
            auto& run = rich->runs[i];
            fields attributes{node.append_child("run"), false};
            run_fields(attributes, run, data.preset ? &data.preset->runs[i] : nullptr);
            if (!attributes.finish())
            {
                return false;
            }
        }

        for (std::size_t i = 0; i < rich->paragraphs.size(); ++i)
        {
            auto& paragraph = rich->paragraphs[i];
            fields attributes{node.append_child("paragraph"), false};
            paragraph_fields(attributes, paragraph,
                             data.preset ? &data.preset->paragraphs[i] : nullptr);
            if (!attributes.finish())
            {
                return false;
            }
        }
    }

    return true;
}
} // namespace atlas::ui_content::detail

namespace atlas::ui_content
{
namespace
{
/// @brief A preset contains appearance only, with no editing or content attributes.
bool preset_fields(detail::fields& xml, text_style_preset& preset)
{
    std::string version = "1";
    xml.value("version", version, true);
    xml.value("name", preset.name, true);
    detail::alignment(xml, preset.style.alignment, nullptr);
    detail::inline_fields(xml, preset.style, nullptr);
    return xml.finish() && version == "1";
}
} // namespace

/// @brief Require a single bounded, attribute-only style definition.
std::optional<text_style_preset> parse_text_style_xml(std::string_view bytes)
{
    pugi::xml_document xml;
    const auto root = detail::read_root(xml, bytes, max_text_style_bytes);
    if (!root || std::string_view{root->name()} != "text-style" || !detail::expect_empty(*root))
    {
        return {};
    }

    detail::fields attributes{*root, true};
    text_style_preset preset;
    if (!preset_fields(attributes, preset))
    {
        return {};
    }

    return create_text_style(std::move(preset.name), preset.style);
}

/// @brief Serialize validated defaults with the current schema version.
std::string write_text_style_xml(const text_style_preset& preset)
{
    auto copy = create_text_style(preset.name, preset.style);
    pugi::xml_document xml;
    detail::fields attributes{xml.append_child("text-style"), false};
    if (!copy || !preset_fields(attributes, *copy))
    {
        return {};
    }

    std::ostringstream output;
    xml.save(output, "  ", pugi::format_default, pugi::encoding_utf8);
    return output.str();
}
} // namespace atlas::ui_content
