/** @file @brief Project-aware authoring paths and durable document callbacks. */
#pragma once
#include "document_file.hpp"
#include <atlas/application/project_descriptor.hpp>

namespace atlas::editor
{
[[nodiscard]] std::filesystem::path
project_document_path(const application::project_descriptor& project,
                      const std::filesystem::path& path);
[[nodiscard]] document_storage
make_project_document_storage(const application::project_descriptor& project,
                              jobs::job_system& jobs, const diagnostics::services& sinks);
} // namespace atlas::editor
