/** @file @brief Headless clipboard policy. */
#include <atlas/input/text_clipboard.hpp>

namespace atlas::input
{
/// @brief No native clipboard is available.
text_clipboard native_text_clipboard()
{
    return {};
}
} // namespace atlas::input
