/** @file @brief Local project creation and host-owned project selection. */
#pragma once
#include "asset_files.hpp"

namespace atlas::editor
{
/// @brief Publish a fresh consumer project and return its descriptor.
[[nodiscard]] std::filesystem::path create_editor_project(const std::filesystem::path& target,
                                                          jobs::job_system& jobs,
                                                          const diagnostics::services& sinks);
/// @brief Review a new project's name, location and resulting folder.
[[nodiscard]] std::optional<std::filesystem::path>
choose_new_project_directory(const ui::palette& palette);
/// @brief Select an existing descriptor through the native file picker.
[[nodiscard]] std::optional<std::filesystem::path> choose_project_descriptor();
/// @brief Select an existing UI document relative to the active authoring folder.
[[nodiscard]] std::optional<std::filesystem::path>
choose_widget_document(const std::filesystem::path& directory);
/// @brief Start the installed editor with a dedicated project lifetime.
void open_project_window(const std::filesystem::path& descriptor, bool warp);
} // namespace atlas::editor
