/** @file @brief Strict YAML bootstrap and non-overlapping project directory ownership. */
#include "project_path.hpp"
#include <array>
#include <atlas/application/project_descriptor.hpp>
#include <fstream>
#include <stdexcept>
#include <vector>
#include <yaml-cpp/yaml.h>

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

/// @brief Parsed mapping with unique, case-sensitive schema keys.
using fields = std::map<std::string, YAML::Node, std::less<>>;

/// @brief Reject duplicate keys even when the YAML library would return the first matching node.
fields read_fields(const YAML::Node& node)
{
    if (!node.IsMap() || node.size() > 32)
    {
        throw std::invalid_argument("Expected a bounded project descriptor mapping");
    }

    fields result;
    for (const auto& entry : node)
    {
        if (!entry.first.IsScalar() || !result.emplace(entry.first.Scalar(), entry.second).second)
        {
            throw std::invalid_argument("Invalid or duplicate project descriptor key");
        }
    }

    return result;
}

/// @brief Remove a recognized field so unsupported fields can be reported.
YAML::Node take(fields& values, std::string_view field)
{
    const auto found = values.find(field);
    if (found == values.end())
    {
        return YAML::Node{YAML::NodeType::Undefined};
    }

    auto entry = values.extract(found);
    return entry.mapped();
}

/// @brief Reject schema keys that remain after parsing.
void require_known(const fields& values)
{
    if (!values.empty())
    {
        throw std::invalid_argument("Unknown project descriptor key: " + values.begin()->first);
    }
}

/// @brief Read a relative path override or supply its schema default.
std::string directory_value(const YAML::Node& node, std::string_view fallback)
{
    if (node.IsDefined() && !node.IsScalar())
    {
        throw std::invalid_argument("Project directories require a scalar path");
    }

    auto value = node.IsDefined() ? node.Scalar() : std::string{fallback};
    if (value.empty() || value.size() > 512 || value.find('\\') != std::string::npos)
    {
        throw std::invalid_argument("Project directories require a portable relative path");
    }

    return value;
}

/// @brief Authorize a directory before any provisioning takes place.
std::filesystem::path resolve_directory(const std::filesystem::path& root, std::string_view value)
{
    const std::filesystem::path relative{value};
    if (relative.has_root_path())
    {
        throw std::invalid_argument("Project directories must be descriptor-relative");
    }

    const auto path = authorize_project_path(root, root / relative);
    if (std::filesystem::exists(path) && !std::filesystem::is_directory(path))
    {
        throw std::invalid_argument("A project directory is occupied by a file");
    }

    return path;
}

/// @brief Reject paths that overlap another project storage owner.
void validate_ownership(const project_descriptor& project, const std::filesystem::path& descriptor)
{
    const auto encryption =
        authorize_project_path(project.root(), project.root() / "bundle-encryption.yaml");
    std::vector<std::filesystem::path> owned{descriptor, project.catalog(), encryption};
    const auto preview = project.root() / "editor-preview.yaml";
    owned.push_back(preview);
    const auto add = [&](const auto& entries)
    {
        for (const auto& [key, path] : entries)
        {
            for (const auto& existing : owned)
            {
                if (project_paths::covers(path, existing) || project_paths::covers(existing, path))
                {
                    throw std::invalid_argument("Project directory overlaps another owner: " + key);
                }
            }

            owned.push_back(path);
        }
    };
    add(project.source_roots());
    for (const auto key : {"engine", "add_ons", "tests", "cache", "generated", "build", "package"})
    {
        const auto& path = project.area(key);
        add(std::array{std::pair{std::string{key}, path}});
    }

    if (project_paths::covers(descriptor, project.catalog()) ||
        project_paths::covers(descriptor, preview) ||
        project_paths::covers(descriptor, encryption) ||
        std::filesystem::is_directory(project.catalog()))
    {
        throw std::invalid_argument("Invalid project catalog destination");
    }
}
} // namespace

/// @brief Resolve the catalog metadata path through the project boundary.
std::filesystem::path project_descriptor::catalog() const
{
    return authorize_project_path(root_, root_ / "atlas.catalog.xml");
}

/// @brief Find a typed source directory by its persisted root key.
const std::filesystem::path& project_descriptor::source_root(std::string_view key) const
{
    const auto found = sources_.find(key);
    if (found == sources_.end())
    {
        throw std::invalid_argument("Unknown catalog source root: " + std::string{key});
    }

    return found->second;
}

/// @brief Find the directory for a named project owner.
const std::filesystem::path& project_descriptor::area(std::string_view key) const
{
    const auto found = areas_.find(key);
    if (found == areas_.end())
    {
        throw std::invalid_argument("Unknown project directory: " + std::string{key});
    }

    return found->second;
}

/// @brief Validate schema and ownership against the descriptor location.
project_descriptor parse_project_descriptor(std::string_view source,
                                            const std::filesystem::path& descriptor)
{
    if (source.empty() || source.size() > descriptor_limit)
    {
        throw std::invalid_argument("Missing, empty or oversized project descriptor");
    }

    project_descriptor project;
    const auto absolute = std::filesystem::absolute(descriptor);
    project.root_ = std::filesystem::canonical(absolute.parent_path());
    const auto selection =
        authorize_project_path(project.root_, project.root_ / absolute.filename());
    try
    {
        const auto documents = YAML::LoadAll(std::string{source});
        if (documents.size() != 1)
        {
            throw std::invalid_argument("Expected a single project descriptor document");
        }

        auto header = read_fields(documents.front());
        const auto version = take(header, "version");
        if (!version.IsScalar() || version.Scalar() != "1")
        {
            throw std::invalid_argument("Unsupported project descriptor version");
        }

        const auto content = take(header, "content");
        auto sources = content.IsDefined() ? read_fields(content) : fields{};
        const auto paths = take(header, "paths");
        auto areas = paths.IsDefined() ? read_fields(paths) : fields{};
        for (const auto& entry : source_defaults)
        {
            project.sources_.emplace(
                entry.key,
                resolve_directory(project.root_,
                                  directory_value(take(sources, entry.field), entry.path)));
        }

        project.areas_.emplace(
            "engine", resolve_directory(project.root_,
                                        directory_value(take(header, "engine"), "vendor/atlas")));
        constexpr std::pair<std::string_view, std::string_view> defaults[] = {
            {"add_ons", "addons"},     {"tests", "tests"},
            {"cache", ".atlas/cache"}, {"generated", ".atlas/generated"},
            {"build", "build"},        {"package", "dist"},
        };
        for (const auto& [key, path] : defaults)
        {
            project.areas_.emplace(
                key, resolve_directory(project.root_, directory_value(take(areas, key), path)));
        }

        require_known(header);
        require_known(sources);
        require_known(areas);
        validate_ownership(project, selection);
    }
    catch (const YAML::Exception& error)
    {
        throw std::invalid_argument("Invalid project YAML: " + std::string{error.what()});
    }

    return project;
}

/// @brief Read bounded descriptor bytes and validate the resulting layout.
project_descriptor load_project_descriptor(const std::filesystem::path& descriptor)
{
    const auto absolute = std::filesystem::absolute(descriptor);
    const auto root = std::filesystem::canonical(absolute.parent_path());
    const auto selection = authorize_project_path(root, root / absolute.filename());
    if (!std::filesystem::is_regular_file(selection))
    {
        throw std::invalid_argument("Expected a regular project descriptor file");
    }

    std::ifstream stream{selection, std::ios::binary};
    std::string bytes(descriptor_limit + 1, '\0');
    stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!stream.eof() || stream.bad())
    {
        throw std::invalid_argument("Cannot read project descriptor within its size limit");
    }

    bytes.resize(static_cast<std::size_t>(stream.gcount()));
    return parse_project_descriptor(bytes, selection);
}
} // namespace atlas::application
