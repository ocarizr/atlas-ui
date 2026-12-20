/** @file @brief Native editor asset origins behind portable storage and acquisition contracts. */
#pragma once
#include "asset_repository.hpp"
#include "palette_authoring.hpp"
#include <atlas/ui_content/material.hpp>

namespace atlas::editor
{
/// @brief Launch VS Code with the project workspace followed by an optional source.
void launch_project_code(std::span<const std::filesystem::path> paths);
/// @brief Register a Lua handler-table source and atomically admit the owning widget edit.
[[nodiscard]] assets::asset_ref
save_widget_script(asset_repository& repository, const assets::source_locator& target,
                   const asset_repository::authored_publication& publish);
/// @brief Read the registered and accepted revision through the native streamer.
[[nodiscard]] std::string read_registered_source(const asset_repository& repository,
                                                 const assets::asset_record& asset,
                                                 jobs::job_system& jobs,
                                                 const diagnostics::services& sinks);
/// @brief Persist the sparse authored material and its typed dependencies.
[[nodiscard]] assets::asset_ref
save_material_asset(asset_repository& repository, const assets::source_locator& target,
                    const ui_content::material_edit& material,
                    std::optional<assets::asset_ref> previous,
                    const asset_repository::authored_publication& publish = {});
/// @brief Publish a sparse override without writing its shared template.
[[nodiscard]] assets::asset_ref
save_material_override(asset_repository& repository, const assets::source_locator& target,
                       const ui_content::material_instance& material, assets::asset_ref previous,
                       const asset_repository::authored_publication& publish);
/// @brief Publish a shader source for the texture-free Atlas UI material ABI.
[[nodiscard]] assets::asset_ref create_material_shader(asset_repository& repository,
                                                       const assets::source_locator& target);
/// @brief Publish canonical ViewModel XML as a new source or revision of a catalog asset.
[[nodiscard]] assets::asset_ref save_view_model_asset(asset_repository& repository,
                                                      std::string_view destination,
                                                      std::string_view xml,
                                                      std::optional<assets::asset_ref> previous);
/// @brief Publish validated localization XML as a copy-on-write catalog revision.
[[nodiscard]] assets::asset_ref
save_localization_asset(asset_repository& repository, std::string_view destination,
                        std::string_view xml, std::optional<assets::asset_ref> previous,
                        const asset_repository::authored_publication& publish = {});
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
choose_asset_file(const std::filesystem::path& initial, bool destination);

/// @brief Entries use a logical catalog root followed by a UTF-8 relative path.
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
[[nodiscard]] content_listing
list_editor_content(const std::filesystem::path& root, std::string_view folder,
                    const application::project_descriptor* project = nullptr);
/// @brief Resolve a browser folder to its authorized physical directory.
[[nodiscard]] std::filesystem::path
locate_content_folder(const std::filesystem::path& root, std::string_view folder,
                      const application::project_descriptor* project);

/// @brief Decode a UTF-8 browser path without using the system code page.
[[nodiscard]] inline std::filesystem::path content_file_path(std::string_view path)
{
    return std::filesystem::path{std::u8string{path.begin(), path.end()}};
}

/// @brief Snapshot a complete catalog into an immutable preview mount.
[[nodiscard]] std::shared_ptr<streaming::catalog_streamer>
mount_editor_assets(const assets::catalog& catalog, const std::filesystem::path& root,
                    jobs::job_system& jobs, const diagnostics::services& sinks);
/// @brief Look up an open UI document by authorized source path.
using ui_draft_lookup = std::function<const ui_content::document*(const std::filesystem::path&)>;

/// @brief Snapshot the saved catalog and any supplied open drafts.
[[nodiscard]] std::shared_ptr<streaming::catalog_streamer>
mount_editor_assets(const asset_repository& repository, const std::filesystem::path& legacy_root,
                    jobs::job_system& jobs, const diagnostics::services& sinks,
                    const assets::catalog* candidate = nullptr, const ui_draft_lookup& drafts = {});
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
