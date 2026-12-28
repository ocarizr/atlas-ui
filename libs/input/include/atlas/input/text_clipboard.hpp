/**
 * @file
 * @brief Synchronous UTF-8 clipboard transport for owner-thread editing.
 */
#pragma once
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace atlas::input
{
/// @brief Empty callbacks disable external clipboard operations.
struct text_clipboard
{
    std::function<std::optional<std::string>()> read{}; ///< Entire validated paste candidate.
    std::function<bool(std::string_view)> write{};      ///< Report transfer before deleting a cut.
};

/// @brief Platform clipboard, or empty transport on headless builds.
text_clipboard native_text_clipboard();
} // namespace atlas::input
