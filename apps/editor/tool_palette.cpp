/** @file @brief Authoring and owner-phase guards prevent extensions from escaping editor colors. */
#include "tool_palette.hpp"

namespace atlas::editor
{
/// @brief The same policy applies to installed shell and project-supplied extension documents.
void validate_tool_palette(const ui_content::document& source, const ui::palette& colors)
{
    if (colors.definition().contract != "atlas.editor.v1")
    {
        throw std::invalid_argument("Editor extensions require the editor palette contract");
    }

    for (const auto& element : source.elements)
    {
        if (element.paint.fill && element.color_key.empty())
        {
            throw std::invalid_argument("Editor chrome requires a semantic paint color: " +
                                        element.id);
        }

        if (!element.color_key.empty())
        {
            (void)colors.find(element.color_key);
        }

        if (element.material || element.paint.material)
        {
            if (element.material_color_key.empty())
            {
                throw std::invalid_argument("Editor materials require a semantic tint: " +
                                            element.id);
            }

            (void)colors.find(element.material_color_key);
        }
    }
}

/// @brief Preserve opacity/shape/transform animation while reserving RGBA ownership to the host.
void validate_tool_palette_commands(const ui::command_batch& batch)
{
    for (const auto& write : batch.writes())
    {
        if (write.field >= ui::property::material_red &&
            write.field <= ui::property::material_alpha)
        {
            throw std::invalid_argument("Editor material colors are owned by its palette");
        }
    }
}
} // namespace atlas::editor
