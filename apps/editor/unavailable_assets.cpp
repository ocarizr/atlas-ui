/** @file @brief Explicit asset-infrastructure availability in SDK-free editor builds. */
#include "asset_files.hpp"
#include "project_commands.hpp"

namespace atlas::editor
{
/// @brief Report native persistence requirements in SDK-free builds.
assets::asset_ref save_material_override(asset_repository&, const assets::source_locator&,
                                         const ui_content::material_instance&, assets::asset_ref,
                                         const asset_repository::authored_publication&)
{
    throw std::logic_error("Material override persistence requires a native asset store");
}

/// @brief Widget script creation needs native atomic source persistence.
assets::asset_ref save_widget_script(asset_repository&, const assets::source_locator&,
                                     const asset_repository::authored_publication&)
{
    throw std::logic_error("Widget script persistence requires a native asset store");
}

/// @brief SDK-free editor hosts cannot read native project sources.
std::string read_registered_source(const asset_repository&, const assets::asset_record&,
                                   jobs::job_system&, const diagnostics::services&)
{
    throw std::logic_error("Reading registered sources requires a native asset store");
}

/// @brief Source authoring requires the native persistence adapter.
assets::asset_ref create_material_shader(asset_repository&, const assets::source_locator&)
{
    throw std::logic_error("Shader source persistence requires a native asset store");
}

/// @brief Opening VS Code requires the native process adapter.
void launch_project_code(std::span<const std::filesystem::path>)
{
    throw std::logic_error("Opening VS Code is unavailable in this build");
}

/// @brief Material authoring requires native atomic source persistence.
assets::asset_ref save_material_asset(asset_repository&, const assets::source_locator&,
                                      const ui_content::material_edit&,
                                      std::optional<assets::asset_ref>,
                                      const asset_repository::authored_publication&)
{
    throw std::logic_error("Material source persistence requires a native asset store");
}

/// @brief Report unavailable native persistence on the portable application target.
assets::asset_ref save_view_model_asset(asset_repository&, std::string_view, std::string_view,
                                        std::optional<assets::asset_ref>)
{
    throw std::logic_error("ViewModel source persistence requires a native asset store");
}

/// @brief Localization persistence requires native atomic source publication.
assets::asset_ref save_localization_asset(asset_repository&, std::string_view, std::string_view,
                                          std::optional<assets::asset_ref>,
                                          const asset_repository::authored_publication&)
{
    throw std::logic_error("Localization source persistence requires a native asset store");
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

/// @brief Descriptor selection requires native window integration.
std::optional<std::filesystem::path> choose_project_descriptor()
{
    throw std::runtime_error("Project selection is unavailable in this build");
}

/// @brief Scaffolding requires the native project storage and Git adapter.
std::filesystem::path create_editor_project(const std::filesystem::path&, jobs::job_system&,
                                            const diagnostics::services&)
{
    throw std::runtime_error("Project creation is unavailable in this build");
}

/// @brief SDK-free builds have no native document picker.
std::optional<std::filesystem::path> choose_widget_document(const std::filesystem::path&)
{
    throw std::runtime_error("Document selection is unavailable in this build");
}

/// @brief A standalone project window requires the native process launcher.
void open_project_window(const std::filesystem::path&, bool)
{
    throw std::runtime_error("Project windows are unavailable in this build");
}

/// @brief SDK-free applications retain the same fixed contract without native persistence.
palette_authoring_services
make_project_palette_services(asset_repository&, const std::filesystem::path&, jobs::job_system&,
                              const diagnostics::services&, const palette_activation&)
{
    throw std::runtime_error("Project palette storage is unavailable in this build");
}

/// @brief Configuration loading requires a native storage implementation.
std::shared_ptr<const ui::palette> restore_project_palette(const asset_repository&,
                                                           const std::filesystem::path&,
                                                           jobs::job_system&,
                                                           const diagnostics::services&)
{
    throw std::runtime_error("Project palette configuration is unavailable in this build");
}

/// @brief Native source and write infrastructure are selected only for supported platforms.
std::unique_ptr<asset_repository>
open_asset_repository(const std::filesystem::path&, jobs::job_system&, const diagnostics::services&)
{
    throw std::runtime_error("Editor asset storage is unavailable in this build");
}

/// @brief Native selection requires a platform integration.
std::optional<std::filesystem::path> choose_asset_file(const std::filesystem::path&, bool)
{
    throw std::runtime_error("Editor asset selection is unavailable in this build");
}

/// @brief Fail explicitly when a build has no native browsing adapter.
content_listing list_editor_content(const std::filesystem::path&, std::string_view,
                                    const application::project_descriptor*)
{
    throw std::runtime_error("Editor asset browsing is unavailable in this build");
}

/// @brief Fail explicitly when no native folder resolver is available.
std::filesystem::path locate_content_folder(const std::filesystem::path&, std::string_view,
                                            const application::project_descriptor*)
{
    throw std::runtime_error("Editor asset browsing is unavailable in this build");
}

/// @brief Report that a build without native storage cannot open a writable project repository.
std::unique_ptr<asset_repository> open_asset_repository(const application::project_descriptor&,
                                                        jobs::job_system&,
                                                        const diagnostics::services&)
{
    throw std::runtime_error("Editor asset storage is unavailable in this build");
}

/// @brief Report that a build without native storage cannot create an editor preview mount.
std::shared_ptr<streaming::catalog_streamer>
mount_editor_assets(const asset_repository&, const std::filesystem::path&, jobs::job_system&,
                    const diagnostics::services&, const assets::catalog*, const ui_draft_lookup&)
{
    throw std::runtime_error("Editor asset mounts are unavailable in this build");
}

/// @brief Preview acquisition uses the same compiled platform boundary.
std::shared_ptr<streaming::catalog_streamer> mount_editor_assets(const assets::catalog&,
                                                                 const std::filesystem::path&,
                                                                 jobs::job_system&,
                                                                 const diagnostics::services&)
{
    throw std::runtime_error("Editor asset mounts are unavailable in this build");
}
} // namespace atlas::editor
