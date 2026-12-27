/** @file @brief Strict UI root schema for typed presentations and popup defaults. */
#include "presentation_xml.hpp"

namespace atlas::ui_content::detail
{
/// @brief Reject presentation options on legacy or incompatible UI roots.
std::optional<presentation_options> read_presentation(pugi::xml_node root)
{
    fields header{root, true};
    std::string version;
    header.value("version", version, true);
    presentation_options result;
    if (version.size() == 1 && version >= "2" && version <= "8")
    {
        std::string kind;
        header.value("kind", kind, true);
        const auto parsed = assets::try_parse_type(kind);
        if (!parsed.has_value())
        {
            return {};
        }

        result.type = *parsed.value_if();
        if (result.type == assets::asset_type::ui && version == "2")
        {
            return {};
        }

        if (result.type == assets::asset_type::popup)
        {
            header.value("modal", result.popup.modal);
            header.value("dismiss-outside", result.popup.dismiss_outside);
            header.value("dismiss-back", result.popup.dismiss_back);
        }
    }
    else if (version != "1")
    {
        return {};
    }

    if (!header.finish() || !validate_presentation(result))
    {
        return {};
    }

    return result;
}

/// @brief Persist only authored options; no live focus or view state enters the source.
void write_presentation(pugi::xml_node root, presentation_options source)
{
    const bool legacy = source.type == assets::asset_type::ui;
    root.append_attribute("version").set_value(legacy ? "1" : "2");
    if (!legacy)
    {
        root.append_attribute("kind").set_value(
            std::string{assets::format_type(source.type)}.c_str());
    }

    if (source.type == assets::asset_type::popup)
    {
        fields header{root, false};
        header.value("modal", source.popup.modal);
        header.value("dismiss-outside", source.popup.dismiss_outside);
        header.value("dismiss-back", source.popup.dismiss_back);
    }
}
} // namespace atlas::ui_content::detail
