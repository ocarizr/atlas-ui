/** @file @brief Shared text field editing and presentation for editor chrome. */
#pragma once
#include "editor_clipboard.hpp"
#include <atlas/input/key.hpp>
#include <atlas/input/text_entry.hpp>

namespace atlas::editor
{
/// @brief Bound shaped text while preserving UTF-8 and the ends of a path.
std::string path_excerpt(std::string value, std::size_t budget);
/// @brief Format the active field's UTF-8 value with its caret and selection.
[[nodiscard]] std::string editor_field_caption(const input::text_entry& draft);
/// @brief Apply a navigation, deletion or clipboard command to the focused draft.
bool edit_field_key(input::text_entry& draft, input::key key, bool control, bool shift,
                    const editor_clipboard& clipboard, std::string& status);
} // namespace atlas::editor
