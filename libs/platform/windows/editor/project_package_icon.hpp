/** @file @brief Install a user-supplied ICO into a staged Windows executable. */
#pragma once
#include <filesystem>

namespace atlas::editor
{
/// @brief Named paths for the two sides of an icon resource update.
struct package_icon_files
{
    std::filesystem::path executable; ///< Private staged executable.
    std::filesystem::path icon;       ///< Explicitly selected ICO.
};

/// @brief Copy bounded ICO image entries into the executable's application icon group.
void set_package_icon(const package_icon_files& files);
} // namespace atlas::editor
