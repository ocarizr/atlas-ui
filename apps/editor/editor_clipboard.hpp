/** @file @brief Owner-thread clipboard transport for single-line authoring drafts. */
#pragma once
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace atlas::editor
{
/// @brief Inject the platform transport independently of Designer draft policy.
struct editor_clipboard
{
    std::function<std::optional<std::string>()> read; ///< Current clipboard text, if available.
    std::function<bool(std::string_view)> write;      ///< Transfer a selected UTF-8 range.
};

/// @brief Bind the current platform's owner-thread clipboard implementation.
editor_clipboard native_editor_clipboard();
} // namespace atlas::editor
