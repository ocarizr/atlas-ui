/** @file @brief Project packaging settings and Windows distribution assembly. */
#pragma once
#include "package_launch.hpp"
#include <atlas/application/project_descriptor.hpp>

namespace atlas::editor
{
/// @brief Inputs stored alongside the project for repeated exports.
struct project_package_settings
{
    application::package_launch launch; ///< Release name, version and Flow graph.
    std::filesystem::path destination;  ///< Parent for the versioned output directory.
    std::filesystem::path runtime;      ///< Installed Windows runtime kit root.
    std::filesystem::path icon;         ///< Optional ICO source.
    std::string profile = "shipping";   ///< Required kit build profile.
};

/// @brief Owner snapshots supplied to the offline cook.
struct project_package_sources
{
    std::string flow;    ///< Compiled authoring graph, or empty for a catalog Flow.
    std::string palette; ///< Serialized project palette.
};

/// @brief Read a project-owned settings sidecar, with defaults for old projects.
std::optional<project_package_settings>
load_project_package_settings(const application::project_descriptor& project);
/// @brief Validate and persist settings without storing bundle secrets.
bool save_project_package_settings(const application::project_descriptor& project,
                                   const project_package_settings& settings);
/// @brief Resolve the most recently published cook in the project's cache.
std::filesystem::path latest_project_cook(const application::project_descriptor& project);
/// @brief Publish a complete cooked generation without assembling a runtime distribution.
std::filesystem::path cook_project_content(const application::project_descriptor& project,
                                           const project_package_settings& settings,
                                           const project_package_sources& sources,
                                           bool incremental);
/// @brief Cook and atomically publish a versioned Windows distribution from saved sources.
std::filesystem::path export_project_package(const application::project_descriptor& project,
                                             const project_package_settings& settings,
                                             const project_package_sources& sources = {},
                                             bool incremental = true);
} // namespace atlas::editor
