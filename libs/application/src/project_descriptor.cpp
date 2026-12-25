/** @file @brief Strict YAML bootstrap and non-overlapping project directory ownership. */
#include "project_path.hpp"
#include <algorithm>
#include <atlas/application/project_descriptor.hpp>
#include <atlas/application/settings_yaml.hpp>
#include <atlas/streaming/bootstrap.hpp>
#include <span>
#include <vector>

namespace atlas::application
{
namespace
{
constexpr std::size_t descriptor_limit =
    std::size_t{64} * 1024; ///< Maximum size of the YAML bootstrap metadata.

/// @brief Map one versioned YAML field to its stable catalog root and default path.
struct source_default
{
    std::string_view field; ///< Descriptor field name.
    std::string_view key;   ///< Persistent catalog root key.
    std::string_view path;  ///< Default path relative to the descriptor directory.
};

/// @brief Specify the typed source roots supported by the version one schema.
constexpr source_default source_defaults[] = {
    {"ui", "ui", "content/ui"},
    {"view_models", "view_model", "content/view_models"},
    {"flows", "flow", "content/flows"},
    {"ui_scripts", "script", "content/scripts/ui"},
    {"application_scripts", "application_script", "content/scripts/application"},
    {"textures", "texture", "content/textures"},
    {"shaders", "shader", "content/shaders"},
    {"materials", "material", "content/materials"},
    {"video", "video", "content/video"},
    {"audio", "audio", "content/audio"},
    {"localization", "localization", "content/localization"},
    {"menus", "menu", "content/menus"},
    {"submenus", "submenu", "content/submenus"},
    {"popups", "popup", "content/popups"},
    {"widgets", "widget", "content/widgets"},
    {"palettes", "palette", "content/palettes"},
};

/// @brief Read a portable, descriptor-relative directory override and preflight ownership.
bool add_directory(project_descriptor::directories& output, const std::filesystem::path& root,
                   const yaml_value* fields, const source_default& entry)
{
    const auto* node = fields ? fields->find(entry.field) : nullptr;
    if (node && !node->scalar)
    {
        return false;
    }

    const auto value = node ? std::string_view{*node->scalar} : entry.path;
    if (value.empty() || value.size() > 512 || value.find('\\') != std::string_view::npos)
    {
        return false;
    }

    const std::filesystem::path relative{value};
    if (relative.has_root_path())
    {
        return false;
    }

    auto path = authorize_project_path(root, root / relative);
    if (!path)
    {
        return false;
    }

    std::error_code error;
    const auto status = std::filesystem::status(*path, error);
    if ((error && error != std::errc::no_such_file_or_directory) ||
        (std::filesystem::exists(status) && !std::filesystem::is_directory(status)))
    {
        return false;
    }

    return output.emplace(entry.key, std::move(*path)).second;
}

/// @brief Reject unknown fields in a group of directory overrides.
bool known_fields(const yaml_value* fields, std::span<const source_default> entries)
{
    return !fields || (fields->is_mapping() &&
                       std::ranges::all_of(fields->fields,
                                           [entries](const auto& field)
                                           {
                                               return std::ranges::find(entries, field.first,
                                                                        &source_default::field) !=
                                                      entries.end();
                                           }));
}

/// @brief Reject overlaps between paths reserved for project metadata and each directory.
bool valid_ownership(const project_descriptor& project, const std::filesystem::path& descriptor)
{
    const auto encryption =
        authorize_project_path(project.root(), project.root() / "bundle-encryption.yaml");
    const auto catalog = project.catalog();
    const auto preview = project.root() / "editor-preview.yaml";
    if (!encryption || !catalog || project_paths::covers(descriptor, *catalog) ||
        project_paths::covers(descriptor, preview) ||
        project_paths::covers(descriptor, *encryption))
    {
        return false;
    }

    std::error_code error;
    if (std::filesystem::is_directory(*catalog, error) ||
        (error && error != std::errc::no_such_file_or_directory))
    {
        return false;
    }

    std::vector<std::filesystem::path> owned{descriptor, *catalog, *encryption, preview};
    const auto add = [&owned](const std::filesystem::path& path)
    {
        for (const auto& existing : owned)
        {
            if (project_paths::covers(path, existing) || project_paths::covers(existing, path))
            {
                return false;
            }
        }

        owned.push_back(path);
        return true;
    };

    for (const auto& entry : project.source_roots())
    {
        if (!add(entry.second))
        {
            return false;
        }
    }

    for (const auto key : {"engine", "add_ons", "tests", "cache", "generated", "build", "package"})
    {
        const auto* path = project.area(key);
        if (!path || !add(*path))
        {
            return false;
        }
    }

    return true;
}

/// @brief Resolve the selected parent before checking the descriptor against project policy.
std::optional<std::filesystem::path> selected_path(const std::filesystem::path& descriptor)
{
    std::error_code error;
    const auto absolute = std::filesystem::absolute(descriptor, error);
    if (error)
    {
        return std::nullopt;
    }

    const auto root = std::filesystem::canonical(absolute.parent_path(), error);
    if (error)
    {
        return std::nullopt;
    }

    return authorize_project_path(root, root / absolute.filename());
}
} // namespace

/// @brief Reauthorize the catalog path at each use.
std::optional<std::filesystem::path> project_descriptor::catalog() const
{
    return authorize_project_path(root_, root_ / "atlas.catalog.xml");
}

/// @brief Find a typed source directory or return null for unknown roots.
const std::filesystem::path* project_descriptor::source_root(std::string_view key) const noexcept
{
    const auto found = sources_.find(key);
    return found == sources_.end() ? nullptr : &found->second;
}

/// @brief Find the directory for a named project owner.
const std::filesystem::path* project_descriptor::area(std::string_view key) const noexcept
{
    const auto found = areas_.find(key);
    return found == areas_.end() ? nullptr : &found->second;
}

/// @brief Validate schema and ownership against the descriptor location.
std::optional<project_descriptor> parse_project_descriptor(std::string_view source,
                                                           const std::filesystem::path& descriptor)
{
    if (source.empty() || source.size() > descriptor_limit)
    {
        return std::nullopt;
    }

    const auto selection = selected_path(descriptor);
    const auto header = read_yaml(source);
    if (!selection || !header || header->text("version") != "1")
    {
        return std::nullopt;
    }

    constexpr source_default areas[] = {
        {"add_ons", "add_ons", "addons"},   {"tests", "tests", "tests"},
        {"cache", "cache", ".atlas/cache"}, {"generated", "generated", ".atlas/generated"},
        {"build", "build", "build"},        {"package", "package", "dist"}};
    const auto* content = header->find("content");
    const auto* paths = header->find("paths");
    const auto expected =
        1U + (content ? 1U : 0U) + (paths ? 1U : 0U) + (header->find("engine") ? 1U : 0U);
    if (header->fields.size() != expected || !known_fields(content, source_defaults) ||
        !known_fields(paths, areas))
    {
        return std::nullopt;
    }

    project_descriptor project;
    project.root_ = selection->parent_path();
    for (const auto& entry : source_defaults)
    {
        if (!add_directory(project.sources_, project.root_, content, entry))
        {
            return std::nullopt;
        }
    }

    for (const auto& entry : areas)
    {
        if (!add_directory(project.areas_, project.root_, paths, entry))
        {
            return std::nullopt;
        }
    }

    if (!add_directory(project.areas_, project.root_, &*header,
                       {"engine", "engine", "vendor/atlas"}) ||
        !valid_ownership(project, *selection))
    {
        return std::nullopt;
    }

    return project;
}

/// @brief Read bounded descriptor bytes and validate the resulting layout.
std::optional<project_descriptor> load_project_descriptor(const std::filesystem::path& descriptor)
{
    const auto selection = selected_path(descriptor);
    if (!selection)
    {
        return std::nullopt;
    }

    const auto bytes = streaming::read_bootstrap(*selection, descriptor_limit);
    if (!bytes.has_value())
    {
        return std::nullopt;
    }

    return parse_project_descriptor(*bytes.value_if(), *selection);
}
} // namespace atlas::application
