/** @file @brief Dispatch asynchronous project build tools from the editor Ribbon. */
#include "editor_view_state.hpp"
#include <chrono>

namespace atlas::editor
{
/// @brief Save and export share the same recovery decision on the authoring thread.
bool editor_view::impl::save_project()
{
    const auto result = projects.save();
    if (result == project_save_status::saved)
    {
        return true;
    }

    status = result == project_save_status::flow_recovery
                 ? "Resolve flow recovery before saving the project"
                 : "Resolve document recovery before saving the project";
    return false;
}

/// @brief Admit a single build and report progress through the workspace status line.
void editor_view::impl::project_build_command(std::string_view target)
{
    auto& build = project_build;
    if (build.pending.valid())
    {
        return;
    }

    if (target == "project-incremental")
    {
        build.incremental = !build.incremental;
        return;
    }

    build.packaging = target == "project-package";
    try
    {
        if (build.packaging ? !projects.package : !projects.cook)
        {
            return;
        }

        if (projects.save && !save_project())
        {
            return;
        }

        if (build.packaging)
        {
            build.pending = projects.package(build.incremental);
            status = "Cooking content and assembling the package...";
        }
        else
        {
            build.pending = projects.cook(build.incremental);
            status = build.incremental ? "Cooking changed project content..."
                                       : "Cooking all project content...";
        }
    }
    catch (const std::exception& error)
    {
        status = error.what();
    }
}

/// @brief Collect the worker result without blocking input or stealing focus from a dialog.
bool editor_view::impl::poll_project_build()
{
    auto& build = project_build;
    if (!build.pending.valid() ||
        build.pending.wait_for(std::chrono::seconds{0}) != std::future_status::ready)
    {
        return false;
    }

    try
    {
        const auto path = build.pending.get().u8string();
        status = build.packaging ? "Package created in " : "Cooked content in ";
        status.append(path.begin(), path.end());
    }
    catch (const std::exception& error)
    {
        status = error.what();
    }

    if (!project_modal() && active_workspace_preferences().ribbon == 4)
    {
        restored_focus = control_action{control_kind::workspace_shell,
                                        build.packaging ? "project-package" : "project-cook"};
    }

    return true;
}
} // namespace atlas::editor
