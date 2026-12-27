/** @file @brief Explicit asset-infrastructure availability in SDK-free editor builds. */
#include "asset_files.hpp"
#include "project_commands.hpp"

namespace atlas::editor
{
/// @brief Report native persistence requirements in SDK-free builds.
std::optional<assets::asset_ref>
save_material_override(asset_repository&, const assets::source_locator&,
                       const ui_content::material_instance&, assets::asset_ref,
                       const asset_repository::authored_publication&)
{
    return {};
}

/// @brief Widget script creation needs native atomic source persistence.
std::optional<assets::asset_ref> save_widget_script(asset_repository&,
                                                    const assets::source_locator&,
                                                    const asset_repository::authored_publication&)
{
    return {};
}

/// @brief SDK-free editor hosts cannot read native project sources.
std::string read_registered_source(const asset_repository&, const assets::asset_record&,
                                   jobs::job_system&, const diagnostics::services&)
{
    return {};
}

/// @brief Source authoring requires the native persistence adapter.
std::optional<assets::asset_ref> create_material_shader(asset_repository&,
                                                        const assets::source_locator&)
{
    return {};
}

/// @brief Opening VS Code requires the native process adapter.
bool launch_project_code(std::span<const std::filesystem::path>)
{
    return {};
}

/// @brief Material authoring requires native atomic source persistence.
std::optional<assets::asset_ref> save_material_asset(asset_repository&,
                                                     const assets::source_locator&,
                                                     const ui_content::material_edit&,
                                                     std::optional<assets::asset_ref>,
                                                     const asset_repository::authored_publication&)
{
    return {};
}

/// @brief Report unavailable native persistence on the portable application target.
std::optional<assets::asset_ref> save_view_model_asset(asset_repository&, std::string_view,
                                                       std::string_view,
                                                       std::optional<assets::asset_ref>)
{
    return {};
}

/// @brief Localization persistence requires native atomic source publication.
std::optional<assets::asset_ref>
save_localization_asset(asset_repository&, std::string_view, std::string_view,
                        std::optional<assets::asset_ref>,
                        const asset_repository::authored_publication&)
{
    return std::nullopt;
}

/// @brief Project selection requires native window integration.
std::filesystem::path default_project_location()
{
    return {};
}

/// @brief Native project directories require platform storage.
std::string project_destination_error(const std::filesystem::path&, const std::filesystem::path&)
{
    return "Project creation is unavailable in this build";
}

/// @brief SDK-free builds have no parent directory picker.
std::optional<std::filesystem::path> browse_project_location(const std::filesystem::path&)
{
    return {};
}

/// @brief Without a picker the host cannot select a project.
std::optional<std::filesystem::path> choose_project_descriptor()
{
    return std::nullopt;
}

/// @brief Scaffolding requires the native project storage and Git adapter.
std::optional<std::filesystem::path>
create_editor_project(const std::filesystem::path&, jobs::job_system&, const diagnostics::services&)
{
    return {};
}

/// @brief SDK-free builds have no native document picker.
std::optional<std::filesystem::path> choose_widget_document(const std::filesystem::path&)
{
    return std::nullopt;
}

/// @brief A standalone project window requires the native process launcher.
bool open_project_window(const std::filesystem::path&, bool)
{
    return {};
}

/// @brief SDK-free applications retain the same fixed contract without native persistence.
palette_authoring_services
make_project_palette_services(asset_repository&, const std::filesystem::path&, jobs::job_system&,
                              const diagnostics::services&, const palette_activation&)
{
    return {};
}

/// @brief Configuration loading requires a native storage implementation.
std::shared_ptr<const ui::palette> restore_project_palette(const asset_repository&,
                                                           const std::filesystem::path&,
                                                           jobs::job_system&,
                                                           const diagnostics::services&)
{
    return {};
}

/// @brief Native source and write infrastructure are selected only for supported platforms.
std::unique_ptr<asset_repository>
open_asset_repository(const std::filesystem::path&, jobs::job_system&, const diagnostics::services&)
{
    return {};
}

/// @brief An absent picker never authorizes a source or destination.
std::optional<std::filesystem::path> choose_asset_file(const std::filesystem::path&, bool)
{
    return std::nullopt;
}

/// @brief Fail explicitly when a build has no native browsing adapter.
std::optional<content_listing> list_editor_content(const std::filesystem::path&, std::string_view,
                                                   const application::project_descriptor*)
{
    return {};
}

/// @brief Fail explicitly when no native folder resolver is available.
std::filesystem::path locate_content_folder(const std::filesystem::path&, std::string_view,
                                            const application::project_descriptor*)
{
    return {};
}

/// @brief Report that a build without native storage cannot open a writable project repository.
std::unique_ptr<asset_repository> open_asset_repository(const application::project_descriptor&,
                                                        jobs::job_system&,
                                                        const diagnostics::services&)
{
    return {};
}

/// @brief Report that a build without native storage cannot create an editor preview mount.
std::shared_ptr<streaming::catalog_streamer>
mount_editor_assets(const asset_repository&, const std::filesystem::path&, jobs::job_system&,
                    const diagnostics::services&, const assets::catalog*, const ui_draft_lookup&)
{
    return {};
}

/// @brief Preview acquisition uses the same compiled platform boundary.
std::shared_ptr<streaming::catalog_streamer> mount_editor_assets(const assets::catalog&,
                                                                 const std::filesystem::path&,
                                                                 jobs::job_system&,
                                                                 const diagnostics::services&)
{
    return {};
}
} // namespace atlas::editor
