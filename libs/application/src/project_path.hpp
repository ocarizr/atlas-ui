/** @file @brief Internal path grammar shared by project authorization and descriptor parsing. */
#pragma once
#include <filesystem>
#include <string_view>

namespace atlas::application::project_paths
{
[[nodiscard]] bool portable_segment(std::string_view value);
[[nodiscard]] bool covers(const std::filesystem::path& directory,
                          const std::filesystem::path& path);
} // namespace atlas::application::project_paths
