/** @file @brief Bind a versioned project descriptor to the shared catalog and streamer. */
#pragma once
#include <atlas/application/project_descriptor.hpp>
#include <atlas/streaming/catalog_streamer.hpp>

namespace atlas::application
{
/// @brief Acquire and parse the selected project's catalog metadata through streaming.
[[nodiscard]] assets::catalog read_project_catalog(const project_descriptor& project,
                                                   jobs::job_system& jobs,
                                                   const diagnostics::services& sinks);
/// @brief Prepare immutable reads only for validated records in the selected project namespace.
[[nodiscard]] streaming::storage_mount prepare_project_mount(const project_descriptor& project,
                                                             const assets::catalog& catalog,
                                                             const diagnostics::services& sinks);
} // namespace atlas::application
