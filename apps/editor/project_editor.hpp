/** @file @brief Project-aware authoring paths and durable document callbacks. */
#pragma once
#include "document_file.hpp"
#include <atlas/application/project_descriptor.hpp>

namespace atlas::editor
{
/// @brief Resolve a document argument relative to the selected project and validate its source
/// root.
[[nodiscard]] std::filesystem::path
project_document_path(const application::project_descriptor& project,
                      const std::filesystem::path& path);
/// @brief Wrap editor persistence in the project document authorization policy.
[[nodiscard]] document_storage
make_project_document_storage(const application::project_descriptor& project,
                              jobs::job_system& jobs, const diagnostics::services& sinks);
} // namespace atlas::editor
