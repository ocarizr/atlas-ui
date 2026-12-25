/** @file @brief Bind project settings, persistence and asynchronous build commands. */
#include "editor_project_actions.hpp"
#include "asset_files.hpp"
#include "project_commands.hpp"
#include "project_editor.hpp"

namespace atlas::editor
{
#ifdef ATLAS_NATIVE_PROJECT_PACKAGING
namespace
{
/// @brief Expose durable project configuration to the Settings form.
project_settings_actions make_project_settings_actions(const project_action_context& context)
{
    project_settings_actions settings_actions;
    settings_actions.load = [context]() -> std::optional<project_settings_data>
    {
        auto loaded = load_project_package_settings(*context.project);
        if (!loaded)
        {
            return {};
        }

        project_settings_data settings{std::move(*loaded), {}};
        if (context.flow)
        {
            settings.flows.emplace_back(assets::asset_id{}, "Current Flow Manager graph");
        }

        const auto catalog = context.repository->snapshot();
        for (const auto& record : catalog.document().records)
        {
            if (record.reference.type == assets::asset_type::flow)
            {
                settings.flows.emplace_back(record.reference.id, record.source.path);
            }
        }

        if (settings.flows.size() == 1)
        {
            settings.values.launch.flow = settings.flows.front().first;
        }

        return settings;
    };
    settings_actions.save = [context](const auto& settings)
    {
        return save_project_package_settings(*context.project, settings);
    };
    settings_actions.encryption = [context]
    {
        return edit_project_bundle_settings(*context.project,
                                            context.repository->snapshot().document().space);
    };
    return settings_actions;
}

/// @brief Bind the two Ribbon tools to the same snapshot and async worker boundary.
void bind_project_build_tools(project_actions& projects, const project_action_context& context)
{
    const auto build = [context, load = projects.settings.load](auto operation)
    {
        auto loaded = load();
        if (!loaded)
        {
            return std::future<std::filesystem::path>{};
        }

        auto settings = std::move(loaded->values);
        auto sources = capture_project_build(context, settings.launch.flow);
        if (!sources)
        {
            return std::future<std::filesystem::path>{};
        }

        return std::async(
            std::launch::async,
            [project = std::make_shared<const application::project_descriptor>(*context.project),
             settings = std::move(settings), sources = std::move(*sources), operation]
            {
                return operation(*project, settings, sources);
            });
    };
    projects.cook = [build](bool incremental)
    {
        return build(
            [incremental](const auto& project, const auto& settings, const auto& sources)
            {
                return cook_project_content(project, settings, sources, incremental);
            });
    };
    projects.package = [build](bool incremental)
    {
        return build(
            [incremental](const auto& project, const auto& settings, const auto& sources)
            {
                return export_project_package(project, settings, sources, incremental);
            });
    };
}
} // namespace
#endif

/// @brief Bind project operations without transferring ownership out of the editor host.
project_actions make_project_actions(const project_action_context& context)
{
    project_actions projects;
    projects.create = [context](const std::filesystem::path& folder)
    {
        const auto descriptor = create_editor_project(folder, context.workers, context.sinks);
        return descriptor && open_project_window(*descriptor, context.warp);
    };
    projects.open = [context]
    {
        if (const auto descriptor = choose_project_descriptor())
        {
            if (descriptor->empty())
            {
                return false;
            }

            std::error_code ec;
            if (context.project &&
                std::filesystem::equivalent(context.project->root(), descriptor->parent_path(), ec))
            {
                return true;
            }

            return !ec && open_project_window(*descriptor, context.warp);
        }

        return true;
    };
    if (context.project)
    {
        projects.save = [context]
        {
            if (context.flow && context.flow->recovery_pending())
            {
                return project_save_status::flow_recovery;
            }

            if (!context.workspace.save_all())
            {
                return project_save_status::document_recovery;
            }

            if (context.flow && context.flow->edit().dirty() &&
                !context.flow->pristine_creation() && !context.flow->save_if_resolved())
            {
                return project_save_status::flow_recovery;
            }

            return project_save_status::saved;
        };
    }

#ifdef ATLAS_NATIVE_PROJECT_PACKAGING
    if (context.project && context.repository)
    {
        projects.settings = make_project_settings_actions(context);
        bind_project_build_tools(projects, context);
    }
#endif

    return projects;
}
} // namespace atlas::editor
