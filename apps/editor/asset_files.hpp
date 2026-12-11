/** @file @brief Native editor asset origins behind portable storage and acquisition contracts. */
#pragma once
#include "asset_repository.hpp"
#include "palette_authoring.hpp"

namespace atlas::editor
{
/// @brief Open or initialize a writable editor-owned typed content origin.
[[nodiscard]] std::unique_ptr<asset_repository>
open_asset_repository(const std::filesystem::path& root, jobs::job_system& jobs,
                      const diagnostics::services& sinks);
/// @brief Open the validated typed roots and project-owned catalog for authoring.
[[nodiscard]] std::unique_ptr<asset_repository>
open_asset_repository(const application::project_descriptor& project, jobs::job_system& jobs,
                      const diagnostics::services& sinks);
/// @brief Ask the native host for an import/relink source or an authorized move destination.
[[nodiscard]] std::optional<std::filesystem::path>
choose_asset_file(const std::filesystem::path& directory, bool destination);
/// @brief Snapshot a complete catalog into an immutable preview mount.
[[nodiscard]] std::shared_ptr<streaming::catalog_streamer>
mount_editor_assets(const assets::catalog& catalog, const std::filesystem::path& root,
                    jobs::job_system& jobs, const diagnostics::services& sinks);
/// @brief Snapshot a repository using its configured project roots when available.
[[nodiscard]] std::shared_ptr<streaming::catalog_streamer>
mount_editor_assets(const asset_repository& repository, const std::filesystem::path& legacy_root,
                    jobs::job_system& jobs, const diagnostics::services& sinks);
/// @brief The host preflights views, invokes persistence, then installs the selected context.
using palette_activation =
    std::function<void(std::shared_ptr<const ui::palette>, const std::function<void()>&)>;
/// @brief Native storage adapter; read bytes only through the catalog streamer.
[[nodiscard]] palette_authoring_services
make_project_palette_services(asset_repository& repository, const std::filesystem::path& root,
                              jobs::job_system& jobs, const diagnostics::services& sinks,
                              const palette_activation& activate);
/// @brief Missing/invalid project preview configuration logs and retains the default project
/// palette.
[[nodiscard]] std::shared_ptr<const ui::palette>
restore_project_palette(const asset_repository& repository, const std::filesystem::path& root,
                        jobs::job_system& jobs, const diagnostics::services& sinks);
} // namespace atlas::editor
