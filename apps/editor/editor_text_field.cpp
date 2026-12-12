/** @file @brief Shared editing and caret display for Atlas editor text fields. */
#include "editor_text_field.hpp"

namespace atlas::editor
{
/// @brief Show the active caret or both ends of the selected range using the text shaper.
std::string editor_field_caption(const input::text_entry& draft)
{
    const auto selected = draft.selection();
    auto label = std::string{draft.value()};
    if (selected.empty())
    {
        label.insert(draft.caret(), "\u258f");
    }
    else
    {
        const auto first = static_cast<std::size_t>(selected.data() - draft.value().data());
        label.insert(first + selected.size(), "\u27e7");
        label.insert(first, "\u27e6");
    }

    return label;
}

/// @brief Clipboard failures preserve both the draft and its current selection.
bool edit_field_key(input::text_entry& draft, input::key key, bool control, bool shift,
                    const editor_clipboard& clipboard, std::string& status)
{
    if (control && key == input::key::a)
    {
        draft.select_all();
        return true;
    }

    if (control && (key == input::key::c || key == input::key::x))
    {
        const auto selected = draft.selection();
        if (selected.empty())
        {
            return false;
        }

        if (!clipboard.write || !clipboard.write(selected))
        {
            status = "Clipboard is unavailable";
        }
        else if (key == input::key::x)
        {
            draft.erase();
        }

        return true;
    }

    if (control && key == input::key::v)
    {
        const auto text = clipboard.read ? clipboard.read() : std::nullopt;
        status = text && draft.replace_selection(*text)
                     ? ""
                     : "Paste requires single-line text within the field limit";
        return true;
    }

    switch (key)
    {
        case input::key::left:
            draft.move(input::text_motion::left, shift);
            break;
        case input::key::right:
            draft.move(input::text_motion::right, shift);
            break;
        case input::key::home:
            draft.move(input::text_motion::start, shift);
            break;
        case input::key::end:
            draft.move(input::text_motion::end, shift);
            break;
        case input::key::backspace:
            draft.backspace();
            break;
        case input::key::erase:
            draft.erase();
            break;
        default:
            return false;
    }

    return true;
}

} // namespace atlas::editor
