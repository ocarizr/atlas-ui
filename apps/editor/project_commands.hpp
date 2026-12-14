/** @file @brief Local project creation and host-owned project selection. */
#pragma once
#include "asset_files.hpp"
#include <atlas/application/project_descriptor.hpp>
#include <atlas/ui/palette.hpp>

namespace atlas::editor
{
/// @brief Publish a fresh consumer project and return its descriptor.
[[nodiscard]] std::filesystem::path create_editor_project(const std::filesystem::path& target,
                                                          jobs::job_system& jobs,
                                                          const diagnostics::services& sinks);
/// @brief Default parent directory offered by the project prompt.
[[nodiscard]] std::filesystem::path default_project_location();
/// @brief Choose a parent directory without publishing project files.
[[nodiscard]] std::optional<std::filesystem::path>
browse_project_location(const std::filesystem::path& initial);
/// @brief Return an actionable message for an unavailable destination.
[[nodiscard]] std::string project_destination_error(const std::filesystem::path& parent,
                                                    const std::filesystem::path& name);
/// @brief Validate a single Windows filesystem component.
[[nodiscard]] bool valid_project_name(const std::filesystem::path& name);
/// @brief Select an existing descriptor through the native file picker.
[[nodiscard]] std::optional<std::filesystem::path> choose_project_descriptor();
/// @brief Select an existing UI document relative to the active authoring folder.
[[nodiscard]] std::optional<std::filesystem::path>
choose_widget_document(const std::filesystem::path& directory);
/// @brief Select an ICO for the distributed executable.
[[nodiscard]] std::optional<std::filesystem::path> choose_project_icon();
/// @brief Start the installed editor with a dedicated project lifetime.
void open_project_window(const std::filesystem::path& descriptor, bool warp);
/// @brief Configure bundle encryption and provision project-scoped credentials.
void edit_project_bundle_settings(const application::project_descriptor& project,
                                  assets::namespace_id space);
/// @brief Open the project settings window using saved, cataloged Flow graphs.
void edit_project_settings(const application::project_descriptor& project,
                           const assets::catalog_document& catalog,
                           const std::function<void()>& save_sources,
                           const std::function<std::string()>& compile_flow,
                           const ui::palette& palette);
} // namespace atlas::editor
