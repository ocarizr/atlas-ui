/** @file @brief Strict editable leaf and nested rich formatting schema. */
#include "xml_text_box.hpp"

namespace atlas::ui_content::detail
{
namespace
{
/// @brief Each override inherits absent attributes from the field.
void inline_fields(fields& xml, ui::text_box_style& style)
{
    xml.value("family", style.family);
    xml.value("fallback", style.fallback);
    xml.value("size", style.size);
    xml.value("weight", style.weight);
    xml.value("italic", style.italic);
    xml.value("underline", style.underline);
    xml.value("strike", style.strike);
    xml.value("red", style.color[0]);
    xml.value("green", style.color[1]);
    xml.value("blue", style.color[2]);
    xml.value("alpha", style.color[3]);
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
    xml.choice("alignment", style.alignment, std::array{"start", "center", "end"});
    inline_fields(xml, style);
}

/// @brief Require explicit byte offsets even for the first run.
void run_fields(fields& xml, ui::text_run& run)
{
    xml.value("start", run.start, true);
    xml.value("length", run.length, true);
    inline_fields(xml, run.style);
}

/// @brief Paragraph order is document order.
void paragraph_fields(fields& xml, ui::paragraph_style& style)
{
    xml.choice("alignment", style.alignment, std::array{"start", "center", "end"});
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
            run_fields(attributes, run);
        }
        else if (name == "paragraph" && format.paragraphs.size() < 4097)
        {
            auto& paragraph = format.paragraphs.emplace_back();
            paragraph.alignment = data.options.style.alignment;
            paragraph_fields(attributes, paragraph);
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
        for (auto& run : rich->runs)
        {
            fields attributes{node.append_child("run"), false};
            run_fields(attributes, run);
            if (!attributes.finish())
            {
                return false;
            }
        }

        for (auto& paragraph : rich->paragraphs)
        {
            fields attributes{node.append_child("paragraph"), false};
            paragraph_fields(attributes, paragraph);
            if (!attributes.finish())
            {
                return false;
            }
        }
    }

    return true;
}
} // namespace atlas::ui_content::detail
