/** @file @brief Editor command-line inputs and authorized document targets. */
#pragma once
#include "document_workspace.hpp"
#include <atlas/application/project_descriptor.hpp>
#include <atlas/result/result.hpp>
#include <span>

namespace atlas::editor
{
/// @brief Explicit document target and graphics preferences.
struct launch_options
{
    std::vector<std::filesystem::path>
        files;            ///< Selected files, each owning an independent session.
    bool recover = false; ///< Restore the active document's checkpoint only by explicit request.
    std::filesystem::path asset_root;              ///< Optional explicit editor content origin.
    std::filesystem::path project_file;            ///< Explicit external project descriptor.
    std::filesystem::path flow;                    ///< Independent graph authoring target.
    std::optional<assets::asset_ref> flow_actions; ///< Optional typed callable entrypoint.
    bool recover_flow =
        false;         ///< Explicit graph checkpoint restoration, independent of UI recovery.
    bool warp = false; ///< Force software rendering.
    bool workspace_shell = false; ///< Opt-in UX readiness prototype.
    bool smoke = false;           ///< Hidden bounded native render exercise.
    bool help = false;            ///< Print command-line usage.
};

using launch_result = result<launch_options, std::string>; ///< Options or an owned diagnostic.

/// @brief Parse arguments after the executable name without touching storage.
[[nodiscard]] launch_result parse_options(std::span<const char* const> arguments);
/// @brief Authorize project targets before creating the editor session.
void resolve_launch_paths(launch_options& options, const application::project_descriptor* project);
/// @brief Choose the native or smoke storage boundary.
document_storage launch_document_storage(const launch_options& options,
                                         const application::project_descriptor* project,
                                         jobs::job_system& workers,
                                         const diagnostics::services& sinks);
/// @brief Open or restore each requested tab through the same workspace.
void open_launch_documents(document_workspace& workspace, const launch_options& options);
} // namespace atlas::editor
