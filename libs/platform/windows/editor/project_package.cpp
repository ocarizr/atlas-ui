/** @file @brief Validate the selected runtime kit and publish a complete Windows distribution. */
#include "project_package.hpp"
#include "content_build.hpp"
#include "document_file.hpp"
#include "project_commands.hpp"
#include "project_package_icon.hpp"
#include <Windows.h>
#include <algorithm>
#include <atlas/application/bundle_settings.hpp>
#include <atlas/application/settings_yaml.hpp>
#include <chrono>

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
fs::path path_from(std::string_view bytes, const fs::path& root)
{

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
bool validate(const project_package_settings& settings)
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
        return false;
    }

    const fs::path executable{std::u8string(name.begin(), name.end())};
    if (!valid_project_name(executable))
    {
        return false;
    }

    if (settings.profile != "debug" && settings.profile != "test" && settings.profile != "shipping")
    {
        return false;
    }

    if (!settings.destination.is_absolute() ||
        (!settings.runtime.empty() && !settings.runtime.is_absolute()) ||
        (!settings.icon.empty() && !settings.icon.is_absolute()))
    {
        return false;
    }

    return true;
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
bool plain_kit_entry(const fs::path& path)
{
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
    {
        return false;
    }

    return true;
}

/// @brief Bind the installed kit to the staged executable's destination.
struct runtime_copy
{
    const fs::path& kit;        ///< Canonical source kit directory.
    const fs::path& executable; ///< Destination executable in the private stage.
};

/// @brief Copy the executable, native DLLs and licenses before publishing the package.
bool copy_runtime(const runtime_copy& paths)
{
    const auto& [kit, executable] = paths;
    const auto game = executable.parent_path();
    const auto bin = application::authorize_project_path(kit, kit / "bin");
    if (!bin || !plain_kit_entry(*bin))
    {
        return false;
    }

    const auto binary = application::authorize_project_path(kit, *bin / "atlas_game.exe");
    std::error_code ec;
    if (!binary || !plain_kit_entry(*binary) || !fs::copy_file(*binary, executable, ec))
    {
        return false;
    }

    for (fs::directory_iterator entry(*bin, ec), end; !ec && entry != end; entry.increment(ec))
    {
        const auto& source = entry->path();
        if (_wcsicmp(source.extension().c_str(), L".dll") == 0 &&
            (!plain_kit_entry(source) || !fs::copy_file(source, game / source.filename(), ec)))
        {
            return false;
        }
    }

    const auto license = kit / "LICENSE";
    if (ec || !plain_kit_entry(license) || !fs::copy_file(license, game / "LICENSE", ec))
    {
        return false;
    }

    const auto licenses = application::authorize_project_path(kit, kit / "licenses");
    if (!licenses)
    {
        return false;
    }

    if (!fs::exists(*licenses, ec))
    {
        return !ec;
    }

    if (!plain_kit_entry(*licenses))
    {
        return false;
    }

    for (fs::recursive_directory_iterator entry(*licenses, ec), end; !ec && entry != end;
         entry.increment(ec))
    {
        const auto& source = entry->path();
        if (!plain_kit_entry(source))
        {
            return false;
        }

        if (entry->is_regular_file(ec))
        {
            const auto target = game / source.lexically_relative(kit);
            fs::create_directories(target.parent_path(), ec);
            if (ec || !fs::copy_file(source, target, ec))
            {
                return false;
            }
        }

        if (ec)
        {
            return false;
        }
    }

    return !ec;
}
} // namespace

/// @brief Resolve a bounded package settings document relative to its project.
std::optional<project_package_settings>
load_project_package_settings(const application::project_descriptor& project)
{
    project_package_settings settings;
    settings.launch.name = utf8(project.root().filename());
    settings.launch.version = "0.1";
    const auto* package = project.area("package");
    const auto file =
        application::authorize_project_path(project.root(), project.root() / settings_file);
    if (!package || !file)
    {
        return {};
    }

    settings.destination = *package;
    std::error_code ec;
    if (!fs::exists(*file, ec))
    {
        if (ec)
        {
            return {};
        }

        return settings;
    }

    const auto bytes =
        content_tools::read_file(project.root(), settings_file, std::size_t{32} * 1024);
    if (!bytes)
    {
        return {};
    }

    const auto node = application::read_yaml(content_tools::as_text(*bytes));
    if (!node || node->text("format") != "1")
    {
        return {};
    }

    for (const auto* key : {"name", "version", "flow", "profile", "destination", "runtime", "icon"})
    {
        const auto value = node->text(key);
        if (!value || value->find('\0') != std::string_view::npos)
        {
            return {};
        }
    }

    settings.launch.name = *node->text("name");
    settings.launch.version = *node->text("version");
    const auto flow = *node->text("flow");
    if (!flow.empty())
    {
        const auto id = assets::try_parse_id(flow);
        if (!id.has_value())
        {
            return {};
        }

        settings.launch.flow = *id.value_if();
    }

    settings.profile = *node->text("profile");
    settings.destination = path_from(*node->text("destination"), project.root());
    settings.runtime = path_from(*node->text("runtime"), project.root());
    settings.icon = path_from(*node->text("icon"), project.root());
    if (!validate(settings))
    {
        return {};
    }

    return settings;
}

/// @brief Validate before replacing any previously published package settings.
bool save_project_package_settings(const application::project_descriptor& project,
                                   const project_package_settings& settings)
{
    if (!validate(settings))
    {
        return false;
    }

    std::string output = "format: 1\n";
    const auto write = [&](std::string_view name, std::string_view value)
    {
        output.append(name);
        output += ": ";
        output += application::quote_yaml(value);
        output += '\n';
    };
    write("name", settings.launch.name);
    write("version", settings.launch.version);
    std::string flow;
    if (settings.launch.flow.local)
    {
        const auto id = assets::try_format_id(settings.launch.flow);
        if (!id.has_value())
        {
            return false;
        }

        flow = *id.value_if();
    }

    write("flow", flow);
    write("profile", settings.profile);
    write("destination", stored_path(settings.destination, project.root()));
    write("runtime", stored_path(settings.runtime, project.root()));
    write("icon", stored_path(settings.icon, project.root()));
    const auto file =
        application::authorize_project_path(project.root(), project.root() / settings_file);
    return file && write_editor_source(*file, output);
}

namespace
{
/// @brief Publish the launch manifest only after the content package succeeds.
bool cook_distribution(const application::project_descriptor& project,
                       const project_package_sources& sources, bool incremental,
                       const staging& stage, application::package_launch launch)
{
    const auto descriptor = project.root() / "atlas.project.yaml";
    const auto game = stage.root / "game";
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
    if (!prepared)
    {
        return false;
    }

    if (prepared->flow)
    {
        launch.flow = *prepared->flow;
    }

    launch.palette = prepared->palette;
    if (!content_tools::package({.input = cooked,
                                 .output = game / "content",
                                 .roots = {},
                                 .encryption_project = launch.encrypted ? descriptor : fs::path{},
                                 .compress = true}))
    {
        return false;
    }

    const auto manifest = application::write_package_launch(launch);
    if (!manifest || !write_editor_source(game / application::package_launch_file, *manifest))
    {
        return false;
    }

    return true;
}
} // namespace

/// @brief Keep incomplete artifacts private until all dependencies are present.
std::filesystem::path export_project_package(const application::project_descriptor& project,
                                             const project_package_settings& settings,
                                             const project_package_sources& sources,
                                             bool incremental)
{
    if (!validate(settings))
    {
        return {};
    }

    auto launch = settings.launch;
    if ((!launch.flow.local && sources.flow.empty()) || settings.runtime.empty())
    {
        return {};
    }

    std::error_code ec;
    const auto kit = fs::canonical(settings.runtime, ec);
    if (ec)
    {
        return {};
    }

    const auto marker = content_tools::read_file(kit, "atlas.runtime", 100);
    if (!marker)
    {
        return {};
    }

    const auto marker_text = content_tools::as_text(*marker);
    if (marker_text != "atlas-runtime-v1\n" + settings.profile + "\n" &&
        marker_text != "atlas-runtime-v1\r\n" + settings.profile + "\r\n")
    {
        return {};
    }

    const auto encryption = application::load_bundle_settings(project);
    if (!encryption)
    {
        return {};
    }

    launch.encrypted = encryption->algorithm != asset_crypto::suite::none;
    const auto name = fs::path{std::u8string(launch.name.begin(), launch.name.end())};
    const auto suffix = fs::path{"-" + launch.version + "-" + settings.profile};
    auto folder = name;
    folder += suffix;
    fs::create_directories(settings.destination, ec);
    if (ec)
    {
        return {};
    }

    const auto parent = fs::canonical(settings.destination, ec);
    if (ec)
    {
        return {};
    }

    if (const auto error = project_destination_error(parent, folder); !error.empty())
    {
        return {};
    }

    auto target = parent / folder;
    const auto reserved =
        parent / (L".atlas-export-" +
                  std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(reserved, ec))
    {
        return {};
    }

    const staging stage{reserved};
    const auto game = stage.root / "game";
    if (!fs::create_directory(game, ec))
    {
        return {};
    }

    auto executable = game / name;
    executable += L".exe";
    if (!copy_runtime({.kit = kit, .executable = executable}))
    {
        return {};
    }

    if (!settings.icon.empty() &&
        !set_package_icon({.executable = executable, .icon = settings.icon}))
    {
        return {};
    }

    if (!cook_distribution(project, sources, incremental, stage, std::move(launch)))
    {
        return {};
    }

    if (!MoveFileW(game.c_str(), target.c_str()))
    {
        return {};
    }

    return target;
}
} // namespace atlas::editor
