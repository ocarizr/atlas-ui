/** @file @brief Publish standalone editor cooks in the configured project cache. */
#include "document_file.hpp"
#include "project_package.hpp"
#include "tools/content/commands.hpp"
#include "tools/content/generation.hpp"
#include <algorithm>
#include <random>
#include <stdexcept>

namespace atlas::editor
{
namespace
{
namespace fs = std::filesystem;
constexpr auto current_cook = "current.txt"; ///< Atomically replaced generation name.
constexpr std::string_view prefix = "cook_"; ///< Owned generation name prefix.

/// @brief Keep build outputs under the explicitly configured project cache.
fs::path cook_cache(const application::project_descriptor& project)
{
    return application::authorize_project_path(project.root(), project.area("cache") / "cooks");
}
} // namespace

/// @brief Resolve a cache hint without traversing a user-supplied path.
std::filesystem::path latest_project_cook(const application::project_descriptor& project)
{
    const auto cache = cook_cache(project);
    if (!fs::is_regular_file(cache / current_cook))
    {
        return {};
    }

    try
    {
        const auto bytes = content_tools::read_file(cache, current_cook, 64);
        const auto name = content_tools::as_text(bytes);
        if (!name.starts_with(prefix) || name.size() == prefix.size() ||
            !std::ranges::all_of(name.substr(prefix.size()),
                                 [](char c)
                                 {
                                     return (c >= '0' && c <= '9') || c == '_';
                                 }))
        {
            return {};
        }

        const auto generation =
            application::authorize_project_path(cache, cache / std::string{name});
        return fs::is_directory(generation) ? generation : fs::path{};
    }
    catch (const std::runtime_error&)
    {
        return {};
    }
    catch (const std::logic_error&)
    {
        return {};
    }
}

/// @brief Cook a fresh generation and update the project hint only after publication.
std::filesystem::path cook_project_content(const application::project_descriptor& project,
                                           const project_package_settings& settings,
                                           const project_package_sources& sources, bool incremental)
{
    if (!settings.launch.flow.local && sources.flow.empty())
    {
        throw std::invalid_argument("Select a startup Flow in Project Settings");
    }

    const auto cache = cook_cache(project);
    fs::create_directories(cache);
    std::random_device random;
    const auto name =
        std::string{prefix} + std::to_string(random()) + "_" + std::to_string(random());
    content_tools::arguments args{.input = project.root() / "atlas.project.yaml",
                                  .output = cache / name,
                                  .roots = {},
                                  .encryption_project = {},
                                  .incremental = true,
                                  .previous =
                                      incremental ? latest_project_cook(project) : fs::path{}};
    if (sources.flow.empty())
    {
        args.roots.push_back({settings.launch.flow, assets::asset_type::flow});
    }

    (void)content_tools::cook_project(args, {sources.flow, sources.palette});
    write_editor_source(cache / current_cook, name);
    return args.output;
}
} // namespace atlas::editor
