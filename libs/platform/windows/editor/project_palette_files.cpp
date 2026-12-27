/** @file @brief Authorized project palette sources and atomic project-owned selection
 * configuration. */
#include "asset_acquisition.hpp"
#include "asset_files.hpp"
#include "document_file.hpp"
#include <algorithm>
#include <atlas/application/settings_yaml.hpp>
#include <atlas/localization/catalog.hpp>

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
                                                   project->root() / "editor-preview.yaml")
            .value_or(std::filesystem::path{});
    }

    std::error_code error;
    const auto canonical = std::filesystem::canonical(root, error);
    if (error)
    {
        return {};
    }

    auto path = std::filesystem::weakly_canonical(canonical / "editor-preview.yaml", error);
    if (error)
    {
        return {};
    }

    if (path.parent_path() != canonical)
    {
        return {};
    }

    return path;
}

/// @brief Persistent selection references an identity rather than a source path or display name.
std::optional<assets::asset_ref> parse_selection(std::string_view source)
{
    if (source.size() > 4096)
    {
        return {};
    }

    const auto yaml = application::read_yaml(source);
    if (!yaml || yaml->fields.size() != 2 || yaml->text("version") != "1" || !yaml->text("palette"))
    {
        return {};
    }

    const auto id = assets::try_parse_id(*yaml->text("palette"));
    if (!id.has_value())
    {
        return {};
    }

    return assets::asset_ref{*id.value_if(), assets::asset_type::palette};
}

/// @brief Every read retains a fresh exact catalog mount through the synchronous owner bootstrap.
std::shared_ptr<const ui::palette>
read_palette(const asset_repository& repository, const std::filesystem::path& root,
             jobs::job_system& jobs, const diagnostics::services& sinks, assets::asset_ref source)
{
    const auto mount = mount_editor_assets(repository, root, jobs, sinks);
    if (!mount)
    {
        return {};
    }

    const auto asset = ui_content::load_palette(source, {.storage = *mount, .diagnostics = sinks});
    return asset ? asset->value : nullptr;
}

/// @brief A new source locator preserves every prior revision's bytes for catalog undo/redo.
std::optional<assets::asset_ref>
save_revision(asset_repository& repository, assets::source_locator locator, assets::asset_type type,
              std::string_view xml, std::optional<assets::asset_ref> reference,
              std::vector<assets::asset_ref> dependencies = {},
              const asset_repository::authored_publication& publish = {},
              std::string_view revision_filename = {})
{
    if (xml.empty())
    {
        return {};
    }

    if (reference)
    {
        const auto info = repository.snapshot().try_resolve(*reference);
        if (!info.has_value())
        {
            return {};
        }

        auto id = assets::format_id(reference->id);
        std::ranges::replace(id, ':', '_');
        const auto prefix = "revisions/" + id + "_" + std::to_string(info.value_if()->revision);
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
std::optional<assets::asset_ref>
save_material_asset(asset_repository& repository, const assets::source_locator& target,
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
std::optional<assets::asset_ref>
save_material_override(asset_repository& repository, const assets::source_locator& target,
                       const ui_content::material_instance& material, assets::asset_ref previous,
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
std::optional<assets::asset_ref> save_view_model_asset(asset_repository& repository,
                                                       std::string_view destination,
                                                       std::string_view xml,
                                                       std::optional<assets::asset_ref> previous)
{
    const auto type = assets::asset_type::view_model;
    return save_revision(repository,
                         {std::string{assets::format_type(type)}, std::string{destination}}, type,
                         xml, previous);
}

/// @brief Keep the collection's name and identity stable across source publications.
std::optional<assets::asset_ref>
save_localization_asset(asset_repository& repository, std::string_view destination,
                        std::string_view xml, std::optional<assets::asset_ref> previous,
                        const asset_repository::authored_publication& publish)
{
    if (!localization::parse_xml(xml).has_value())
    {
        return std::nullopt;
    }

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
    const auto path = configuration(repository, root);
    if (path.empty() || document_exists(path))
    {
        const auto selection =
            path.empty() ? std::nullopt : parse_selection(read_editor_source(path, jobs, sinks));
        if (selection)
        {
            if (auto palette = read_palette(repository, root, jobs, sinks, *selection))
            {
                return palette;
            }
        }

        diagnostics::write(sinks, diagnostics::log_level::warning, "editor.palette",
                           "Invalid project preview selection");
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
    std::error_code error;
    const auto canonical = std::filesystem::canonical(root, error);
    if (error)
    {
        return {};
    }

    return {
        [&repository]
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
                return std::optional<assets::asset_ref>{};
            }

            return save_revision(repository, {"palette", std::string{name} + ".xml"},
                                 assets::asset_type::palette, xml, reference);
        },
        [&repository, canonical = canonical, activate](auto reference, auto value)
        {
            const auto text = "version: 1\npalette: '" + assets::format_id(reference.id) + "'\n";
            return activate && activate(std::move(value),
                                        [&]
                                        {
                                            const auto path = configuration(repository, canonical);
                                            return !path.empty() && write_editor_source(path, text);
                                        });
        }};
}
} // namespace atlas::editor
