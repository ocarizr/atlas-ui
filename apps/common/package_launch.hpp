/** @file @brief Launch metadata adjacent to a packaged game executable. */
#pragma once
#include <atlas/assets/catalog.hpp>
#include <filesystem>
#include <optional>

namespace atlas::application
{
inline constexpr auto package_launch_file = "atlas.launch.yaml"; ///< Relocation anchor.

/// @brief Return the actual executable folder on Windows, including Unicode paths.
std::filesystem::path game_directory(const char* executable);

/// @brief Bundle launch values persisted with a distribution.
struct package_launch
{
    std::string name;       ///< Window title.
    std::string version;    ///< Published project version.
    assets::asset_id flow;  ///< Flow Manager graph whose initial nodes drive startup.
    bool encrypted = false; ///< Require the project's credential provider.
    std::optional<assets::asset_id> palette{}; ///< Prepared project palette in the same bundle.
};

/// @brief Read bounded metadata from a known local distribution directory.
package_launch read_package_launch(const std::filesystem::path& path);
/// @brief Encode launch metadata without embedding machine paths or credentials.
std::string write_package_launch(const package_launch& launch);
} // namespace atlas::application
