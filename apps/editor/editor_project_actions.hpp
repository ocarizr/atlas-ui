/** @file @brief Lifetimes borrowed by owner-thread project commands. */
#pragma once
#include "editor_view.hpp"
#include <atlas/application/project_descriptor.hpp>

namespace atlas::editor
{
/// @brief Borrow project services for the lifetime of the editor's Ribbon callbacks.
struct project_action_context
{
    const application::project_descriptor* project; ///< Active descriptor, if present.
    asset_repository* repository;                   ///< Saved project asset catalog.
    editor_flow::persistence* flow;                 ///< Current Flow Manager document.
    document_workspace& workspace;                  ///< Open document owners.
    const std::filesystem::path& asset_root;        ///< Source root for project palette lookup.
    jobs::job_system& workers;                      ///< Editor's application worker pool.
    const diagnostics::services& sinks;             ///< Project operation diagnostics.
    bool warp; ///< Preserve software rendering when opening another editor.
};

/// @brief Bind project operations while the owning session remains live.
project_actions make_project_actions(const project_action_context& context);
#ifdef ATLAS_NATIVE_PROJECT_PACKAGING
/// @brief Capture the current Flow and palette before handing immutable values to a worker.
std::optional<project_package_sources> capture_project_build(const project_action_context& context,
                                                             assets::asset_id flow);
#endif
} // namespace atlas::editor
