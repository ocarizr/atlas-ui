/** @file @brief Shared text field editing and presentation for editor chrome. */
#pragma once
#include "editor_clipboard.hpp"
#include <atlas/input/key.hpp>
#include <atlas/input/text_entry.hpp>

namespace atlas::editor
{
/// @brief Report rejected source text without changing the active editor field.
[[nodiscard]] inline bool admit_field(input::text_status result, std::string& status)
{
    switch (result)
    {
        case input::text_status::ok:
            return true;
        case input::text_status::invalid_capacity:
            status = "Text entry needs a positive capacity";
            break;
        case input::text_status::capacity_exceeded:
            status = "Text entry capacity exceeded";
            break;
        case input::text_status::invalid_utf8:
            status = "Invalid UTF-8 text entry";
            break;
        case input::text_status::invalid_control:
            status = "Text entry contains an unsupported control character";
            break;
    }

    return false;
}

/// @brief Bound shaped text while preserving UTF-8 and the ends of a path.
std::string path_excerpt(std::string value, std::size_t budget);
/// @brief Format the active field's UTF-8 value with its caret and selection.
[[nodiscard]] std::string editor_field_caption(const input::text_entry& draft);
/// @brief Apply a navigation, deletion or clipboard command to the focused draft.
bool edit_field_key(input::text_entry& draft, input::key key, bool control, bool shift,
                    const editor_clipboard& clipboard, std::string& status);
} // namespace atlas::editor
