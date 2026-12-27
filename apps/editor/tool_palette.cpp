/** @file @brief Authoring and owner-phase guards prevent extensions from escaping editor colors. */
#include "tool_palette.hpp"

namespace atlas::editor
{
/// @brief The same policy applies to installed shell and project-supplied extension documents.
bool validate_tool_palette(const ui_content::document& source, const ui::palette& colors)
{
    if (colors.definition().contract != "atlas.editor.v1")
    {
        return false;
    }

    for (const auto& element : source.elements)
    {
        if (element.paint.fill && element.color_key.empty())
        {
            return false;
        }

        if (!element.color_key.empty())
        {
            if (!colors.try_find(element.color_key))
            {
                return false;
            }
        }

        if (element.material || element.paint.material)
        {
            if (element.material_color_key.empty())
            {
                return false;
            }

            if (!colors.try_find(element.material_color_key))
            {
                return false;
            }
        }
    }

    return true;
}

/// @brief Preserve opacity/shape/transform animation while reserving RGBA ownership to the host.
bool validate_tool_palette_commands(const ui::command_batch& batch)
{
    for (const auto& write : batch.writes())
    {
        if (write.field >= ui::property::material_red &&
            write.field <= ui::property::material_alpha)
        {
            return false;
        }
    }

    return true;
}
} // namespace atlas::editor
