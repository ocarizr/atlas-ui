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
            options.flow_actions =
                assets::asset_ref{assets::parse_id(arguments[++i]), assets::asset_type::script};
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
void resolve_launch_paths(launch_options& options, const application::project_descriptor* project)
{
    if (!project)
    {
        if (options.files.empty())
        {
            options.files.emplace_back("atlas-ui.xml");
        }

        return;
    }

    options.asset_root = project->root();
    if (options.files.empty())
    {
        options.files.push_back(project->source_root("ui") / "atlas-ui.xml");
    }

    for (auto& file : options.files)
    {
        file = project_document_path(*project, file);
        (void)project_document_path(*project, recovery_path(file));
    }

    const auto graph = options.flow.empty() ? project->source_root("flow") / "atlas-flow.xml"
                                            : project->root() / options.flow;
    options.flow = application::authorize_project_source(*project, "flow", graph);
    (void)application::authorize_project_source(*project, "flow",
                                                editor_flow::recovery_path(options.flow));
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
        storage.read = [](const auto&) -> std::optional<ui_content::document>
        {
            return {};
        };
    }

    return storage;
}

/// @brief Open each launch target using the explicitly selected recovery policy.
void open_launch_documents(document_workspace& workspace, const launch_options& options)
{
    for (const auto& file : options.files)
    {
        const auto absolute = std::filesystem::absolute(file);
        if (options.recover)
        {
            (void)workspace.open_recovery(absolute);
        }
        else
        {
            (void)workspace.open(absolute);
        }
    }
}
} // namespace atlas::editor
