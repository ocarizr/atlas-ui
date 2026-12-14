/** @file @brief Install a user-supplied ICO into a staged Windows executable. */
#pragma once
#include <filesystem>

namespace atlas::editor
{
/// @brief Copy bounded ICO image entries into the executable's application icon group.
void set_package_icon(const std::filesystem::path& executable, const std::filesystem::path& icon);
} // namespace atlas::editor
