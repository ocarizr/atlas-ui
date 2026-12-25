/** @file @brief Publish standalone editor cooks in the configured project cache. */
#include "content_build.hpp"
#include "document_file.hpp"
#include "project_package.hpp"
#include <algorithm>
#include <chrono>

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
    const auto* area = project.area("cache");
    if (!area)
    {
        return {};
    }

    return application::authorize_project_path(project.root(), *area / "cooks")
        .value_or(fs::path{});
}
} // namespace

/// @brief Resolve a cache hint without traversing a user-supplied path.
std::filesystem::path latest_project_cook(const application::project_descriptor& project)
{
    const auto cache = cook_cache(project);
    std::error_code ec;
    if (cache.empty() || !fs::is_regular_file(cache / current_cook, ec))
    {
        return {};
    }

    const auto bytes = content_tools::read_file(cache, current_cook, 64);
    if (!bytes)
    {
        return {};
    }

    const auto name = content_tools::as_text(*bytes);
    if (!name.starts_with(prefix) || name.size() == prefix.size() ||
        !std::ranges::all_of(name.substr(prefix.size()),
                             [](char c)
                             {
                                 return (c >= '0' && c <= '9') || c == '_';
                             }))
    {
        return {};
    }

    const auto generation = application::authorize_project_path(cache, cache / std::string{name});
    return generation && fs::is_directory(*generation, ec) ? *generation : fs::path{};
}

/// @brief Cook a fresh generation and update the project hint only after publication.
std::filesystem::path cook_project_content(const application::project_descriptor& project,
                                           const project_package_settings& settings,
                                           const project_package_sources& sources, bool incremental)
{
    if (!settings.launch.flow.local && sources.flow.empty())
    {
        return {};
    }

    const auto cache = cook_cache(project);
    if (cache.empty())
    {
        return {};
    }

    std::error_code ec;
    fs::create_directories(cache, ec);
    if (ec)
    {
        return {};
    }

    const auto name = std::string{prefix} +
                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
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

    if (!content_tools::cook_project(args, {sources.flow, sources.palette}))
    {
        return {};
    }

    if (!write_editor_source(cache / current_cook, name))
    {
        return {};
    }

    return args.output;
}
} // namespace atlas::editor
