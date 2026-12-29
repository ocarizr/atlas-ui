/**
 * @file
 * @brief Synchronous UTF-8 clipboard transport for owner-thread editing.
 */
#pragma once
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace atlas::input
{
constexpr std::size_t formatted_clipboard_limit =
    std::size_t{4} * 1024 * 1024; ///< Companion byte limit.

/// @brief Empty callbacks disable external clipboard operations.
struct text_clipboard
{
    std::function<std::optional<std::string>()> read{}; ///< Entire validated paste candidate.
    std::function<bool(std::string_view)> write{};      ///< Report transfer before deleting a cut.
    std::function<std::optional<std::string>()> read_formatted{}; ///< Optional Atlas rich payload.
    std::function<bool(std::string_view, std::string_view)>
        write_formatted{}; ///< Plain text and rich payload together.
};

/// @brief Platform clipboard, or empty transport on headless builds.
text_clipboard native_text_clipboard();
} // namespace atlas::input
