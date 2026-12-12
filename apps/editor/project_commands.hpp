/** @file @brief Local project creation and host-owned project selection. */
#pragma once
#include "asset_files.hpp"

namespace atlas::editor
{
/// @brief Publish a fresh consumer project and return its descriptor.
[[nodiscard]] std::filesystem::path create_editor_project(const std::filesystem::path& target,
                                                          jobs::job_system& jobs,
                                                          const diagnostics::services& sinks);
/// @brief Select a new project directory name or an existing descriptor.
[[nodiscard]] std::optional<std::filesystem::path> choose_project_path(bool create);
/// @brief Start the installed editor with a dedicated project lifetime.
void open_project_window(const std::filesystem::path& descriptor, bool warp);
} // namespace atlas::editor
