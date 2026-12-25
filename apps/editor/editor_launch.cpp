/** @file @brief Validate editor invocation and resolve project and recovery paths. */
#include "editor_launch.hpp"
#include "document_file.hpp"
#include "project_editor.hpp"
#include <atlas/application/runtime_literal.hpp>
#include <atlas/editor_flow/persistence.hpp>

namespace atlas::editor
{
/// @brief Parse editor options before touching native graphics or storage.
launch_result parse_options(std::span<const char* const> arguments)
{
    launch_options options;
    std::optional<bool> shell;
    for (std::size_t i = 0; i < arguments.size(); ++i)
    {
        const std::string_view argument = arguments[i];
        if (argument == "--document" || argument == "--project" || argument == "--asset-root" ||
            argument == "--flow" || argument == "--flow-actions")
        {
            if (i + 1 == arguments.size() || std::string_view{arguments[i + 1]}.empty() ||
                std::string_view{arguments[i + 1]}.starts_with("--"))
            {
                return launch_result::failure(std::string{argument} + " requires a value");
            }
        }

        if (argument == "--document")
        {
            options.files.emplace_back(arguments[++i]);
        }
        else if (argument == "--recover")
        {
            options.recover = true;
        }
        else if (argument == "--asset-root")
        {
            options.asset_root = arguments[++i];
        }
        else if (argument == "--project")
        {
            if (!options.project_file.empty())
            {
                return launch_result::failure(
                    std::string{"--project requires exactly one descriptor path"});
            }

            options.project_file = arguments[++i];
        }
        else if (argument == "--flow")
        {
            options.flow = arguments[++i];
        }
        else if (argument == "--recover-flow")
        {
            options.recover_flow = true;
        }
        else if (argument == "--flow-actions")
        {
            const auto id = assets::try_parse_id(arguments[++i]);
            if (!id.has_value())
            {
                return launch_result::failure(
                    std::string{"--flow-actions requires a valid script id"});
            }

            options.flow_actions = assets::asset_ref{*id.value_if(), assets::asset_type::script};
        }
        else if (argument == "--warp")
        {
            options.warp = true;
        }
        else if (argument == "--workspace-shell" || argument == "--classic-shell")
        {
            shell = argument == "--workspace-shell";
        }
        else if (argument == "--graphics-smoke-test")
        {
            options.smoke = true;
        }
        else if (argument == "--help")
        {
            options.help = true;
        }
        else
        {
            return launch_result::failure(
                ATLAS_RUNTIME_LITERAL("Unknown editor option; use --help"));
        }
    }

    options.workspace_shell = shell.value_or(!options.smoke);
    if (!options.project_file.empty() && !options.asset_root.empty())
    {
        return launch_result::failure(std::string{"--project and --asset-root cannot be combined"});
    }

    return launch_result::success(std::move(options));
}

/// @brief Resolve explicit project authoring paths before the host starts allocating resources.
bool resolve_launch_paths(launch_options& options, const application::project_descriptor* project)
{
    if (!project)
    {
        if (options.files.empty())
        {
            options.files.emplace_back("atlas-ui.xml");
        }

        return true;
    }

    options.asset_root = project->root();
    const auto* ui_root = project->source_root("ui");
    const auto* flow_root = project->source_root("flow");
    if (!ui_root || !flow_root)
    {
        return false;
    }

    if (options.files.empty())
    {
        options.files.push_back(*ui_root / "atlas-ui.xml");
    }

    for (auto& file : options.files)
    {
        file = project_document_path(*project, file);
        if (file.empty() || project_document_path(*project, recovery_path(file)).empty())
        {
            return false;
        }
    }

    const auto graph =
        options.flow.empty() ? *flow_root / "atlas-flow.xml" : project->root() / options.flow;
    const auto authorized = application::authorize_project_source(*project, "flow", graph);
    if (!authorized || !application::authorize_project_source(
                           *project, "flow", editor_flow::recovery_path(*authorized)))
    {
        return false;
    }

    options.flow = *authorized;
    return true;
}

/// @brief Keep graphics smoke tests independent of authored document reads.
document_storage launch_document_storage(const launch_options& options,
                                         const application::project_descriptor* project,
                                         jobs::job_system& workers,
                                         const diagnostics::services& sinks)
{
    auto storage = project ? make_project_document_storage(*project, workers, sinks)
                           : make_document_storage(workers, sinks);
    if (options.smoke)
    {
        storage.exists = [](const auto&)
        {
            return false;
        };
        storage.read = [](const auto&) -> std::optional<ui_content::document>
        {
            return {};
        };
    }

    return storage;
}

/// @brief Open each launch target using the explicitly selected recovery policy.
bool open_launch_documents(document_workspace& workspace, const launch_options& options)
{
    for (const auto& file : options.files)
    {
        std::error_code error;
        const auto absolute = std::filesystem::absolute(file, error);
        if (error ||
            !(options.recover ? workspace.open_recovery(absolute) : workspace.open(absolute)))
        {
            return false;
        }
    }

    return workspace.try_active() != nullptr;
}
} // namespace atlas::editor
