/** @file @brief Bounded Unicode clipboard access owned by the editor window thread. */
#include "editor_clipboard.hpp"
#include <atlas/input/text_clipboard.hpp>

namespace atlas::editor
{
/// @brief Use the same native Unicode transport as runtime fields.
editor_clipboard native_editor_clipboard()
{
    auto clipboard = input::native_text_clipboard();
    return {clipboard.read, clipboard.write};
}
} // namespace atlas::editor
