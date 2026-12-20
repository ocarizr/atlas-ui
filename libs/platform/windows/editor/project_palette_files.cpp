/** @file @brief Authorized project palette sources and atomic project-owned selection
 * configuration. */
#include "asset_acquisition.hpp"
#include "asset_files.hpp"
#include "document_file.hpp"
#include <algorithm>
#include <atlas/localization/catalog.hpp>
#include <yaml-cpp/yaml.h>

namespace atlas::editor
{
namespace
{
/// @brief Configuration belongs to the supplied project root; junctions cannot escape it.
std::filesystem::path configuration(const asset_repository& repository,
                                    const std::filesystem::path& root)
{
    if (const auto* project = repository.project_layout())
    {
        return application::authorize_project_path(project->root(),
                                                   project->root() / "editor-preview.yaml");
    }

    const auto canonical = std::filesystem::canonical(root);
    const auto path = std::filesystem::weakly_canonical(canonical / "editor-preview.yaml");
    if (path.parent_path() != canonical)
    {
        throw std::invalid_argument("Project palette configuration escapes its root");
    }

    return path;
}

/// @brief Persistent selection references an identity rather than a source path or display name.
assets::asset_ref parse_selection(std::string_view source)
{
    if (source.size() > 4096)
    {
        throw std::length_error("Project preview configuration exceeds budget");
    }

    const auto document = YAML::Load(std::string{source});
    if (!document.IsMap() || document.size() != 2)
    {
        throw std::invalid_argument("Project preview configuration requires version and palette");
    }

    bool version = false, palette = false;
    for (const auto& entry : document)
    {
        const auto key = entry.first.as<std::string>();
        auto* seen = key == "version" ? &version : key == "palette" ? &palette : nullptr;
        if (!seen || *seen || !entry.second.IsScalar())
        {
            throw std::invalid_argument(
                "Unknown, duplicate or nonscalar preview configuration field");
        }

        *seen = true;
    }

    if (!version || !palette || document["version"].as<unsigned>() != 1)
    {
        throw std::invalid_argument("Unsupported project preview configuration version");
    }

    return {assets::parse_id(document["palette"].as<std::string>()), assets::asset_type::palette};
}

/// @brief Every read retains a fresh exact catalog mount through the synchronous owner bootstrap.
std::shared_ptr<const ui::palette>
read_palette(const asset_repository& repository, const std::filesystem::path& root,
             jobs::job_system& jobs, const diagnostics::services& sinks, assets::asset_ref source)
{
    const auto mount = mount_editor_assets(repository, root, jobs, sinks);
    return ui_content::load_palette(source, {.storage = *mount, .diagnostics = sinks}).value;
}

/// @brief A new source locator preserves every prior revision's bytes for catalog undo/redo.
assets::asset_ref save_revision(asset_repository& repository, assets::source_locator locator,
                                assets::asset_type type, std::string_view xml,
                                std::optional<assets::asset_ref> reference,
                                std::vector<assets::asset_ref> dependencies = {},
                                const asset_repository::authored_publication& publish = {},
                                std::string_view revision_filename = {})
{
    if (reference)
    {
        const auto info = repository.snapshot().resolve(*reference);
        auto id = assets::format_id(reference->id);
        std::ranges::replace(id, ':', '_');
        const auto prefix = "revisions/" + id + "_" + std::to_string(info.revision);
        const auto ending =
            revision_filename.empty() ? ".xml" : "/" + std::string{revision_filename};
        locator.path = prefix + ending;
        for (unsigned suffix = 0; suffix < 32 && document_exists(repository.locate(locator));
             ++suffix)
        {
            locator.path.assign(prefix).append("_").append(std::to_string(suffix)).append(ending);
        }
    }

    const auto bytes = std::make_shared<const streaming::asset_bytes>(xml.begin(), xml.end());
    return repository.write_authored(locator, type,
                                     {bytes, std::move(dependencies), asset_source_hash(*bytes)},
                                     reference, publish);
}
} // namespace

/// @brief Publish a template or incomplete draft with its exact input references.
assets::asset_ref save_material_asset(asset_repository& repository,
                                      const assets::source_locator& target,
                                      const ui_content::material_edit& material,
                                      std::optional<assets::asset_ref> previous,
                                      const asset_repository::authored_publication& publish)
{
    std::vector<assets::asset_ref> dependencies;
    for (const auto reference : {material.shader, material.texture})
    {
        if (reference)
        {
            dependencies.push_back(*reference);
        }
    }

    return save_revision(repository, target, assets::asset_type::material,
                         ui_content::write_material_edit_xml(material), previous,
                         std::move(dependencies), publish);
}

/// @brief Persist only the override asset and its explicit dependencies.
assets::asset_ref save_material_override(asset_repository& repository,
                                         const assets::source_locator& target,
                                         const ui_content::material_instance& material,
                                         assets::asset_ref previous,
                                         const asset_repository::authored_publication& publish)
{
    std::vector dependencies{material.source};
    if (material.texture)
    {
        dependencies.push_back(*material.texture);
    }

    return save_revision(repository, target, assets::asset_type::material,
                         ui_content::write_material_xml(material), previous,
                         std::move(dependencies), publish);
}

/// @brief Publish ViewModel XML with the shared revision-safe asset writer.
assets::asset_ref save_view_model_asset(asset_repository& repository, std::string_view destination,
                                        std::string_view xml,
                                        std::optional<assets::asset_ref> previous)
{
    const auto type = assets::asset_type::view_model;
    return save_revision(repository,
                         {std::string{assets::format_type(type)}, std::string{destination}}, type,
                         xml, previous);
}

/// @brief Keep the collection's name and identity stable across source publications.
assets::asset_ref save_localization_asset(asset_repository& repository,
                                          std::string_view destination, std::string_view xml,
                                          std::optional<assets::asset_ref> previous,
                                          const asset_repository::authored_publication& publish)
{
    (void)localization::parse_xml(xml);
    const auto type = assets::asset_type::localization;
    return save_revision(repository, {"localization", std::string{destination}}, type, xml,
                         previous, {}, publish,
                         destination.substr(destination.find_last_of('/') + 1));
}

/// @brief Errors at restart are visible diagnostics; no invalid snapshot is installed.
std::shared_ptr<const ui::palette> restore_project_palette(const asset_repository& repository,
                                                           const std::filesystem::path& root,
                                                           jobs::job_system& jobs,
                                                           const diagnostics::services& sinks)
{
    try
    {
        const auto path = configuration(repository, root);
        if (document_exists(path))
        {
            return read_palette(repository, root, jobs, sinks,
                                parse_selection(read_editor_source(path, jobs, sinks)));
        }
    }
    catch (const std::exception& error)
    {
        diagnostics::write(sinks, diagnostics::log_level::warning, "editor.palette", error.what());
    }

    return default_project_palette();
}

/// @brief The repository and job pool outlive the returned owner-only callbacks.
palette_authoring_services make_project_palette_services(asset_repository& repository,
                                                         const std::filesystem::path& root,
                                                         jobs::job_system& jobs,
                                                         const diagnostics::services& sinks,
                                                         const palette_activation& activate)
{
    const auto canonical = std::filesystem::canonical(root);
    return {[&repository]
            {
                std::vector<palette_choice> choices;
                for (const auto& row : repository.browse(assets::asset_type::palette))
                {
                    choices.push_back({row.record.reference, row.record.source.path});
                }

                return choices;
            },
            [&repository, canonical = canonical, &jobs, sinks](auto source)
            {
                return read_palette(repository, canonical, jobs, sinks, source);
            },
            [&repository](std::string_view name, const auto& value, auto reference)
            {
                const auto xml = ui_content::write_palette_xml(value);
                if (xml.size() > ui_content::max_palette_bytes || !ui::valid_palette_key(name))
                {
                    throw std::invalid_argument("Invalid or oversized authored palette");
                }

                return save_revision(repository, {"palette", std::string{name} + ".xml"},
                                     assets::asset_type::palette, xml, reference);
            },
            [&repository, canonical = canonical, activate](auto reference, auto value)
            {
                const auto text =
                    "version: 1\npalette: '" + assets::format_id(reference.id) + "'\n";
                activate(std::move(value),
                         [&]
                         {
                             write_editor_source(configuration(repository, canonical), text);
                         });
            }};
}
} // namespace atlas::editor
