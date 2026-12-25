/** @file @brief Bounded strict YAML preferences; semantic palette content remains XML. */
#include "editor_theme.hpp"
#include <atlas/application/settings_yaml.hpp>

namespace atlas::editor
{
/// @brief Decode schema version one before publishing any overrides.
std::optional<theme_preferences> parse_theme_preferences(std::string_view yaml)
{
    if (yaml.size() > ui_content::max_palette_bytes)
    {
        return {};
    }

    const auto source = application::read_yaml(yaml);
    if (!source || source->text("version") != "1" || !source->text("preset"))
    {
        return {};
    }

    theme_preferences result{std::string{*source->text("preset")}, {}};
    const auto preset = editor_preset(result.preset);
    const auto* overrides = source->find("overrides");
    if (!preset || source->fields.size() != (overrides ? 3U : 2U))
    {
        return {};
    }

    if (overrides)
    {
        if (!overrides->is_mapping() || overrides->fields.size() > ui::max_palette_colors)
        {
            return {};
        }

        for (const auto& [key, field] : overrides->fields)
        {
            if (!field.scalar || !preset->try_find(key))
            {
                return {};
            }

            const auto value = ui_content::parse_color(*field.scalar);
            if (!value)
            {
                return {};
            }

            result.overrides.push_back({key, ui_content::format_color(*value)});
        }
    }

    return result;
}

/// @brief Serialize only known swatch keys and canonical colors.
std::string write_theme_preferences(const theme_preferences& value)
{
    const auto preset = editor_preset(value.preset);
    auto overrides = value.overrides;
    if (!preset || !normalize_theme_overrides(overrides))
    {
        return {};
    }

    auto yaml = "version: 1\npreset: " + value.preset + "\noverrides:";
    if (overrides.empty())
    {
        yaml += " {}";
    }

    for (const auto& [key, hex] : overrides)
    {
        const auto parsed = ui_content::parse_color(hex);
        if (!parsed || !preset->try_find(key))
        {
            return {};
        }

        yaml += "\n  " + key + ": " + application::quote_yaml(ui_content::format_color(*parsed));
    }

    return yaml + "\n";
}
} // namespace atlas::editor
