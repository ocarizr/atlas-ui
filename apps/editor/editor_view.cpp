/** @file @brief Editor owner loop for transactional commands and cached panel presentation. */
#include "asset_files.hpp"
#include "editor_view_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>

namespace atlas::editor
{
/// @brief Attach clipboard access without giving the Designer a native window dependency.
void editor_view::bind_clipboard(editor_clipboard clipboard)
{
    impl_->clipboard = clipboard;
    impl_->designer.bind_clipboard(std::move(clipboard));
}

/// @brief Build the next tool privately and skip invalid contributions.
void editor_view::impl::cycle_tool()
{
    if (!tools)
    {
        return;
    }

    const auto entries = tools->tools();
    for (auto next = tool_index + 1; next <= entries.size(); ++next)
    {
        auto candidate =
            std::make_unique<tool_panel>(entries[next - 1], false, sinks, theme.context());
        if (!candidate->valid())
        {
            diagnostics::write(sinks, diagnostics::log_level::warning, "editor.tools",
                               "Invalid tool skipped");
            status = "Invalid tool skipped";
            continue;
        }

        (void)candidate->paint(tool_bounds, layout, paint);
        active_tool = std::move(candidate);
        tool_index = next;
        return;
    }

    active_tool.reset();
    tool_index = 0;
}

/// @brief Compose the graph tool independently from ordinary document panels.
void editor_view::impl::compose_flow(panel_plan& plan, ui::layout_rect bounds)
{
    if (!flow)
    {
        return;
    }

    if (flow->visible)
    {
        plan.controls.clear();
        plan.shell = {};
        plan.preview = {8, 8, std::max(1.F, bounds.width - 16), std::max(1.F, bounds.height - 42)};
        flow->append(plan, layout, paint, session());
    }

    plan.controls.push_back({{bounds.width - 156, bounds.height - 28, 72, 24},
                             {0.14F, 0.21F, 0.30F, 1},
                             flow->visible ? "UI view" : "Flow",
                             {control_kind::flow_toggle, {}}});
}

/// @brief Workspace lifecycle controls remain independent from element inspector composition.
void editor_view::impl::compose_workspace(panel_plan& plan, ui::layout_rect bounds)
{
    if (workspace)
    {
        const auto y = bounds.height - 28;
        plan.preview.height = std::max(1.0F, plan.preview.height - 28);
        plan.controls.push_back({{8, y, 100, 24},
                                 {0.14F, 0.21F, 0.30F, 1},
                                 "Next document",
                                 {control_kind::cycle_document, {}}});
        plan.controls.push_back({{114, y, 64, 24},
                                 {0.14F, 0.21F, 0.30F, 1},
                                 "Close",
                                 {control_kind::close_document, {}}});
        plan.controls.push_back({{184, y, 72, 24},
                                 {0.14F, 0.21F, 0.30F, 1},
                                 "Recover",
                                 {control_kind::recover_document, {}}});
        plan.controls.push_back(
            {{264, y, std::max(1.0F, bounds.width - 272), 24},
             {0, 0, 0, 0},
             path().filename().string() +
                 (workspace->recovery_pending() ? " | Recovery available" : "")});
    }
}

/// @brief Build the render packet only when document, viewport or control state changes.
void editor_view::impl::rebuild(ui::layout_rect bounds, float scale)
{
    diagnostics::operation_measurement scope{sinks, {"editor.panels", "editor"}};
    if (workspace_shell)
    {
        auto plan = compose_workspace_shell(bounds);
        publish(plan, bounds, scale);
        return;
    }

    page = std::min(page, (session().document().elements.size() - 1) / hierarchy_page_size);
    std::optional<shell_areas> areas;
    ui::paint_snapshot shell_paint;
    if (shell && bounds.width >= 520 && bounds.height >= 240)
    {
        const bool region = shell->region_visible(
            "inspector_controls", !generation_fields.visible && !accessibility_fields.visible &&
                                      !theme_fields.visible &&
                                      !(project_palettes && project_palettes->visible));
        shell_paint = shell->paint(bounds, layout, paint);
        areas =
            shell_areas{shell->area("hierarchy"), shell->area("inspector"), shell->area("preview")};
        if (areas->hierarchy.width < 100 || areas->inspector.width < 100 ||
            areas->preview.width < 32 || !region)
        {
            diagnostics::write(sinks, diagnostics::log_level::warning, "editor.shell",
                               "Missing or undersized shell panels");
            shell.reset();
            areas.reset();
            shell_paint = {};
            status = "Recovery mode";
        }
    }

    auto plan = make_panels(session(), {bounds.width, bounds.height}, page, status,
                            areas ? &*areas : nullptr);
    compose_inspectors(plan);
    plan.shell = std::move(shell_paint);
    compose_workspace(plan, bounds);

    shell_visible = areas.has_value();
    if (shell_visible)
    {
        shell->append_labels(plan.controls);
    }

    tool_bounds = plan.preview;
    if (active_tool && !(assets && assets->visible) && !(flow && flow->visible))
    {
        plan.tool = active_tool->paint(tool_bounds, layout, paint);
        active_tool->append_labels(plan.controls);
    }

    if (tools && !tools->tools().empty())
    {
        const auto title =
            tool_index == 0 ? std::string{"Tools"} : tools->tools()[tool_index - 1].title;
        plan.controls.push_back(
            {{plan.preview.x + 88, plan.preview.y - 28, std::max(1.f, plan.preview.width - 96), 24},
             {0.14f, 0.21f, 0.30f, 1},
             title,
             {control_kind::cycle_tool, {}}});
    }

    if (assets && !(flow && flow->visible))
    {
        plan.controls.push_back({{bounds.width - 80, bounds.height - 28, 72, 24},
                                 {0.14F, 0.21F, 0.30F, 1},
                                 "Assets",
                                 {control_kind::assets_toggle, {}}});
        if (assets->visible)
        {
            assets->append(plan);
        }
    }

    compose_flow(plan, bounds);
    if (project_palettes && !(flow && flow->visible) && !generation_fields.visible &&
        !accessibility_fields.visible && !theme_fields.visible)
    {
        project_palettes->append(plan);
    }

    publish(plan, bounds, scale);
}

/// @brief Retain focus via logical action identity across chrome reconstruction.
void editor_view::impl::publish(panel_plan& plan, ui::layout_rect bounds, float scale)
{
    auto focus = restored_focus ? std::exchange(restored_focus, std::nullopt)
                 : chrome       ? chrome->focused_action()
                                : std::nullopt;
    if (workspace_shell && focus &&
        std::ranges::none_of(plan.controls,
                             [&](const auto& item)
                             {
                                 return item.enabled && item.action == *focus;
                             }))
    {
        focus = control_action{control_kind::workspace_shell,
                               "ribbon:" + std::to_string(workspace_shell->ribbon)};
    }

    if (!plan.flow_preview && !plan.tool)
    {
        const auto preview = plan.fitted_preview ? ui::layout_rect{0, 0, plan.fitted_preview->width,
                                                                   plan.fitted_preview->height}
                                                 : plan.preview;
        session().measure_preview(layout.update(session().preview(), preview));
    }

    const auto old_owner = chrome ? chrome->input().session_id() : 0;
    auto candidate = std::make_unique<panel_scene>(plan, session().preview(), bounds, scale, layout,
                                                   paint, sinks, focus);
    if (chrome && !candidate->labels_ready())
    {
        restored_focus = std::move(focus);
        return;
    }

    chrome = std::move(candidate);
    if (old_owner && focus_owner == old_owner)
    {
        focus_owner = chrome->input().session_id();
    }

    viewport = bounds;
    density = scale;
    theme_revision = theme.context()->revision();
}

/// @brief Initialize reusable layout/paint services on the main owner.
editor_view::editor_view(document_session& session, jobs::job_system& jobs,
                         std::filesystem::path file, const diagnostics::services& sinks,
                         const tool_registry* tools)
    : impl_{std::make_unique<impl>(session, jobs, std::move(file), sinks, tools)}
{
}

/// @brief Release main-owned input state after the render loop drains retained packets.
editor_view::~editor_view() = default;

/// @brief Expose the composition root's explicit chrome theme and persistence hook.
editor_theme& editor_view::theme()
{
    return impl_->theme;
}

/// @brief The application retains repository services through every panel callback and frame.
void editor_view::bind_assets(asset_repository& repository, std::filesystem::path root)
{
    impl_->flow_mount = [&repository, root, workers = &impl_->jobs, sinks = impl_->sinks]
    {
        return mount_editor_assets(repository, root, *workers, sinks);
    };
    impl_->flow_draft_mount = [&repository, root, state = impl_.get()]
    {
        return mount_editor_assets(
            repository, root, state->jobs, state->sinks, nullptr,
            [state](const std::filesystem::path& path) -> const ui_content::document*
            {
                if (state->workspace)
                {
                    return state->workspace->draft_for(path);
                }

                if (state->session().dirty() && state->path() == path)
                {
                    return &state->session().document();
                }

                return nullptr;
            });
    };
    impl_->project_palettes = std::make_unique<palette_panel>(
        make_project_palette_services(
            repository, root, impl_->jobs, impl_->sinks,
            [state = impl_.get()](auto value, const auto& persist)
            {
                if (state->flow)
                {
                    if (!state->flow->require_preview_palette(*value))
                    {
                        return false;
                    }
                }

                if (state->workspace)
                {
                    if (!state->workspace->select_palette(std::move(value), persist))
                    {
                        return false;
                    }
                }
                else
                {
                    if (!state->session().select_palette(std::move(value), persist))
                    {
                        return false;
                    }
                }

                if (state->flow)
                {
                    state->flow->bind_preview_palette(state->session().palette_context());
                }

                return true;
            }),
        impl_->sinks);
    impl_->view_models = std::make_unique<view_model_panel>(repository, impl_->jobs, impl_->sinks,
                                                            impl_->flow_mount);
    impl_->translations =
        std::make_unique<localization_panel>(repository, impl_->jobs, impl_->sinks);
    impl_->assets = std::make_unique<asset_panel>(repository, std::move(root));
    impl_->chrome.reset();
}

/// @brief Persistent graph storage remains owned by the application, not the visual panel.
void editor_view::bind_flow(editor_flow::persistence& document, asset_repository* repository,
                            std::shared_ptr<std::pmr::memory_resource> memory,
                            const std::string& identity_scope)
{
    impl_->flow = std::make_unique<flow_panel>(document, impl_->sinks, repository,
                                               std::move(memory), identity_scope);
    impl_->chrome.reset();
}

/// @brief Bounded discovery never invokes an action or condition implementation.
bool editor_view::bind_flow_module(std::span<const scripting::source_asset> sources,
                                   scripting::callable_module entry)
{
    if (!impl_->flow)
    {
        return false;
    }

    if (!impl_->flow->register_module(sources, std::move(entry)))
    {
        return false;
    }

    impl_->chrome.reset();
    return true;
}

/// @brief Preview runtime borrows the same job pool and retains its own mount lifetime.
bool editor_view::bind_flow_preview(std::shared_ptr<streaming::catalog_streamer> storage,
                                    std::shared_ptr<std::pmr::memory_resource> memory)
{
    if (!impl_->flow)
    {
        return false;
    }

    if (!impl_->flow->bind_preview(impl_->jobs.dispatcher(), std::move(storage), std::move(memory)))
    {
        return false;
    }

    if (!impl_->session().palette_context())
    {
        impl_->session().select_palette(default_project_palette());
    }

    impl_->flow->bind_preview_palette(impl_->session().palette_context());
    impl_->flow->preview_mount_factory(impl_->flow_draft_mount);
    return true;
}

/// @brief The workspace remains the sole owner of documents as selection changes.
editor_view::editor_view(document_workspace& workspace, jobs::job_system& jobs,
                         const diagnostics::services& sinks, const tool_registry* tools)
    : editor_view{workspace.active(), jobs, workspace.path(), sinks, tools}
{
    impl_->workspace = &workspace;
    impl_->legacy_session = nullptr;
}

} // namespace atlas::editor
