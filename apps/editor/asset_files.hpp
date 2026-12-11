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
/// @brief Ask the native host for an import/relink source or an authorized move destination.
[[nodiscard]] std::optional<std::filesystem::path>
choose_asset_file(const std::filesystem::path& initial, bool destination);

/// @brief Paths are relative to the current typed workspace and use UTF-8.
struct content_source
{
    std::string path;       ///< Relative path encoded in UTF-8.
    bool directory = false; ///< Folder entry when true.
};

/// @brief Bound the metadata returned for a browsing scope.
struct content_listing
{
    std::vector<content_source> entries; ///< Entries reachable inside the authorized roots.
    bool truncated = false;              ///< The scan reached its entry budget.
};

/// @brief Read bounded directory metadata without following directory or file links.
[[nodiscard]] content_listing list_editor_content(const std::filesystem::path& root,
                                                  std::string_view folder);

/// @brief Decode a UTF-8 browser path without using the system code page.
[[nodiscard]] inline std::filesystem::path content_file_path(std::string_view path)
{
    return std::filesystem::path{std::u8string{path.begin(), path.end()}};
}

/// @brief Snapshot a complete catalog into an immutable preview mount.
[[nodiscard]] std::shared_ptr<streaming::catalog_streamer>
mount_editor_assets(const assets::catalog& catalog, const std::filesystem::path& root,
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
