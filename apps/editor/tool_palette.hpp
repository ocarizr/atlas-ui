/** @file @brief Editor-only palette policy, independent of unrestricted project UI authoring. */
#pragma once
#include <atlas/ui_content/palette.hpp>

namespace atlas::editor
{
/// @brief Painted extension chrome requires editor semantic keys; fallback literals are not active.
void validate_tool_palette(const ui_content::document& source, const ui::palette& colors);
/// @brief Reject color writes from Lua, MVVM and animation before applying any command in the
/// batch.
void validate_tool_palette_commands(const ui::command_batch& batch);
} // namespace atlas::editor
