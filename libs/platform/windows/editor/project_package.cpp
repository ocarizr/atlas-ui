/** @file @brief Validate the selected runtime kit and publish a complete Windows distribution. */
#include "project_package.hpp"
#include "document_file.hpp"
#include "project_commands.hpp"
#include "project_package_icon.hpp"
#include "tools/content/commands.hpp"
#include "tools/content/generation.hpp"
#include <Windows.h>
#include <algorithm>
#include <atlas/application/bundle_settings.hpp>
#include <random>
#include <yaml-cpp/yaml.h>

namespace atlas::editor
{
namespace
{
namespace fs = std::filesystem;
constexpr auto settings_file = "project_package.yaml"; ///< Public authoring settings.

/// @brief Store paths with portable separators and UTF-8 characters.
std::string utf8(const fs::path& path)
{
    const auto bytes = path.generic_u8string();
    return {bytes.begin(), bytes.end()};
}

/// @brief Resolve relative settings against the active project directory.
fs::path path_from(const YAML::Node& node, const fs::path& root)
{
    const auto bytes = node.as<std::string>();
    const fs::path path{std::u8string(bytes.begin(), bytes.end())};
    return path.empty() || path.is_absolute() ? path : root / path;
}

/// @brief Store project-local paths relative to the descriptor for relocation.
std::string stored_path(const fs::path& path, const fs::path& root)
{
    const auto relative = path.lexically_relative(root);
    return utf8(!relative.empty() && *relative.begin() != ".." ? relative : path);
}

/// @brief Reject invalid names, versions, profiles and unresolved paths before writing.
void validate(const project_package_settings& settings)
{
    const auto& name = settings.launch.name;
    const auto& version = settings.launch.version;
    if (name.empty() || name.size() > 200 || version.empty() || version.size() > 32 ||
        version.front() == '.' || version.back() == '.' || version.find("..") != version.npos ||
        !std::ranges::all_of(version,
                             [](char digit)
                             {
                                 return digit == '.' || (digit >= '0' && digit <= '9');
                             }))
    {
        throw std::invalid_argument(
            "Enter a project name and numeric version such as 0.1 or 1.0.0");
    }

    const fs::path executable{std::u8string(name.begin(), name.end())};
    if (!valid_project_name(executable))
    {
        throw std::invalid_argument("Enter a project name valid for a Windows executable");
    }

    if (settings.profile != "debug" && settings.profile != "test" && settings.profile != "shipping")
    {
        throw std::invalid_argument("Select Debug, Test or Shipping");
    }

    if (!settings.destination.is_absolute() ||
        (!settings.runtime.empty() && !settings.runtime.is_absolute()) ||
        (!settings.icon.empty() && !settings.icon.is_absolute()))
    {
        throw std::invalid_argument(
            "Enter absolute paths for the destination, runtime kit and icon");
    }
}

/// @brief Delete only the directory reserved by this export.
struct staging
{
    fs::path root; ///< Private sibling of the final output.

    /// @brief Clean up the reserved staging directory on success or failure.
    ~staging()
    {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
};

/// @brief Kit members use native Windows names. Reject links before copying or descending.
void require_plain_kit_entry(const fs::path& path)
{
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
    {
        throw std::invalid_argument("Runtime kit contains a missing file or filesystem link.");
    }
}

/// @brief Bind the installed kit to the staged executable's destination.
struct runtime_copy
{
    const fs::path& kit;        ///< Canonical source kit directory.
    const fs::path& executable; ///< Destination executable in the private stage.
};

/// @brief Copy the executable, native DLLs and licenses before publishing the package.
void copy_runtime(const runtime_copy& paths)
{
    const auto& [kit, executable] = paths;
    const auto game = executable.parent_path();
    const auto bin = application::authorize_project_path(kit, kit / "bin");
    const auto binary = application::authorize_project_path(kit, bin / "atlas_game.exe");
    require_plain_kit_entry(bin);
    require_plain_kit_entry(binary);
    fs::copy_file(binary, executable);
    for (const auto& entry : fs::directory_iterator(bin))
    {
        const auto& source = entry.path();
        if (_wcsicmp(source.extension().c_str(), L".dll") == 0)
        {
            require_plain_kit_entry(source);
            fs::copy_file(source, game / source.filename());
        }
    }

    const auto license = kit / "LICENSE";
    require_plain_kit_entry(license);
    fs::copy_file(license, game / "LICENSE");
    const auto licenses = application::authorize_project_path(kit, kit / "licenses");
    if (fs::exists(licenses))
    {
        require_plain_kit_entry(licenses);
        for (const auto& entry : fs::recursive_directory_iterator(licenses))
        {
            const auto& source = entry.path();
            require_plain_kit_entry(source);
            const auto target = game / source.lexically_relative(kit);
            if (entry.is_regular_file())
            {
                fs::create_directories(target.parent_path());
                fs::copy_file(source, target);
            }
        }
    }
}
} // namespace

/// @brief Load settings beside the descriptor and supply defaults for older projects.
project_package_settings
load_project_package_settings(const application::project_descriptor& project)
{
    project_package_settings settings;
    settings.launch.name = utf8(project.root().filename());
    settings.launch.version = "0.1";
    settings.destination = project.area("package");
    const auto file =
        application::authorize_project_path(project.root(), project.root() / settings_file);
    if (!fs::exists(file))
    {
        return settings;
    }

    const auto bytes =
        content_tools::read_file(project.root(), settings_file, std::size_t{32} * 1024);
    const auto node = YAML::Load(std::string{content_tools::as_text(bytes)});
    if (node["format"].as<unsigned>() != 1)
    {
        throw std::invalid_argument("Unsupported project packaging settings version");
    }

    settings.launch.name = node["name"].as<std::string>();
    settings.launch.version = node["version"].as<std::string>();
    if (const auto flow = node["flow"].as<std::string>(); !flow.empty())
    {
        settings.launch.flow = assets::parse_id(flow);
    }

    settings.profile = node["profile"].as<std::string>();
    settings.destination = path_from(node["destination"], project.root());
    settings.runtime = path_from(node["runtime"], project.root());
    settings.icon = path_from(node["icon"], project.root());
    return settings;
}

/// @brief Persist validated choices through the editor's atomic source writer.
void save_project_package_settings(const application::project_descriptor& project,
                                   const project_package_settings& settings)
{
    validate(settings);
    YAML::Emitter output;
    output << YAML::BeginMap << YAML::Key << "format" << YAML::Value << 1 << YAML::Key << "name"
           << YAML::Value << settings.launch.name << YAML::Key << "version" << YAML::Value
           << settings.launch.version << YAML::Key << "flow" << YAML::Value
           << (settings.launch.flow.local ? assets::format_id(settings.launch.flow) : "")
           << YAML::Key << "profile" << YAML::Value << settings.profile << YAML::Key
           << "destination" << YAML::Value << stored_path(settings.destination, project.root())
           << YAML::Key << "runtime" << YAML::Value << stored_path(settings.runtime, project.root())
           << YAML::Key << "icon" << YAML::Value << stored_path(settings.icon, project.root())
           << YAML::EndMap;
    write_editor_source(
        application::authorize_project_path(project.root(), project.root() / settings_file),
        output.c_str());
}

/// @brief Build into a private staging directory and publish only a complete distribution.
std::filesystem::path export_project_package(const application::project_descriptor& project,
                                             const project_package_settings& settings,
                                             const project_package_sources& sources,
                                             bool incremental)
{
    validate(settings);
    auto launch = settings.launch;
    if ((!launch.flow.local && sources.flow.empty()) || settings.runtime.empty())
    {
        throw std::invalid_argument("Select a saved Flow and an installed runtime kit");
    }

    const auto kit = fs::canonical(settings.runtime);
    const auto marker = content_tools::read_file(kit, "atlas.runtime", 100);
    const auto marker_text = content_tools::as_text(marker);
    if (marker_text != "atlas-runtime-v1\n" + settings.profile + "\n" &&
        marker_text != "atlas-runtime-v1\r\n" + settings.profile + "\r\n")
    {
        throw std::invalid_argument("Choose a runtime kit built for the " + settings.profile +
                                    " profile.");
    }

    const auto descriptor = project.root() / "atlas.project.yaml";
    launch.encrypted =
        application::load_bundle_settings(project).algorithm != asset_crypto::suite::none;
    const auto name = fs::path{std::u8string(launch.name.begin(), launch.name.end())};
    const auto suffix = fs::path{"-" + launch.version + "-" + settings.profile};
    auto folder = name;
    folder += suffix;
    fs::create_directories(settings.destination);
    const auto parent = fs::canonical(settings.destination);
    if (const auto error = project_destination_error(parent, folder); !error.empty())
    {
        throw std::invalid_argument(error);
    }

    const auto target = parent / folder;
    const auto reserved = parent / (L".atlas-export-" + std::to_wstring(std::random_device{}()));
    if (!fs::create_directory(reserved))
    {
        throw std::runtime_error("Cannot reserve a temporary package directory");
    }

    const staging stage{reserved};
    const auto game = stage.root / "game";
    fs::create_directory(game);
    auto executable = game / name;
    executable += L".exe";
    copy_runtime({.kit = kit, .executable = executable});
    if (!settings.icon.empty())
    {
        set_package_icon({.executable = executable, .icon = settings.icon});
    }

    const auto cooked = stage.root / "cooked";
    content_tools::arguments cook_args{.input = descriptor,
                                       .output = cooked,
                                       .roots = {},
                                       .encryption_project = {},
                                       .previous =
                                           incremental ? latest_project_cook(project) : fs::path{}};
    if (sources.flow.empty())
    {
        cook_args.roots.push_back({launch.flow, assets::asset_type::flow});
    }

    const auto prepared = content_tools::cook_project(cook_args, {sources.flow, sources.palette});
    if (prepared.flow)
    {
        launch.flow = *prepared.flow;
    }

    launch.palette = prepared.palette;
    content_tools::package({.input = cooked,
                            .output = game / "content",
                            .roots = {},
                            .encryption_project = launch.encrypted ? descriptor : fs::path{},
                            .compress = true});
    write_editor_source(game / application::package_launch_file,
                        application::write_package_launch(launch));
    if (!MoveFileW(game.c_str(), target.c_str()))
    {
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                "Publish package directory");
    }

    return target;
}
} // namespace atlas::editor
