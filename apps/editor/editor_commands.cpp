/** @file @brief Document commands and timed checkpointing outside UI dispatch. */
#include "document_file.hpp"
#include "editor_view_state.hpp"
#include <atlas/diagnostics/instrumentation.hpp>

namespace atlas::editor
{
/// @brief Commit a Lua source to the active widget only after explicit ribbon confirmation.
void editor_view::impl::widget_script_command(std::string_view target)
{
    auto& widget = session();
    const auto& models = widget.document().models;
    if (target == "cancel")
    {
        script_prompt.reset();
    }
    else if (target == "begin")
    {
        if (widget.document().script || models.empty())
        {
            throw std::invalid_argument("Choose a widget with an attached ViewModel context");
        }

        const auto stem = path().stem().u8string();
        script_prompt.emplace(widget_script_prompt{
            widget.identity(),
            assets->widget_script_destination(std::string{stem.begin(), stem.end()})});
    }
    else if (script_prompt && script_prompt->owner == widget.identity() && !models.empty())
    {
        if (target == "context")
        {
            script_prompt->context = (script_prompt->context + 1) % models.size();
        }
        else if (target == "confirm")
        {
            assets->create_widget_script(widget, script_prompt->destination,
                                         models.at(script_prompt->context % models.size()).name,
                                         jobs, sinks);
            script_prompt.reset();
            status = "Widget script created";
        }
    }
}

/// @brief Launch or create the document-owned code without consulting visual selection.
bool editor_view::impl::execute_code_action(const control_action& action)
{
    if (!assets || action.kind != control_kind::assets_content)
    {
        return false;
    }

    if (action.target.starts_with("widget-script/"))
    {
        widget_script_command(action.target.substr(14));
    }
    else if (action.target == "open-project-code")
    {
        assets->open_code();
    }
    else if (action.target == "open-widget-code")
    {
        const auto& behavior = session().document().script;
        if (!behavior)
        {
            throw std::invalid_argument("Attach a Lua source in Widget settings");
        }

        assets->open_code(behavior->script.source);
    }
    else
    {
        return false;
    }

    return true;
}

/// @brief Keep the compact creation form reachable and focus the draft name.
void editor_view::impl::reveal_material_inspector(const control_action& action)
{
    const bool creating =
        action.kind == control_kind::assets_content && action.target == "create-material";
    if ((!creating && action.kind != control_kind::assets_select) || !assets ||
        !assets->material_inspector_visible() || !workspace_shell ||
        workspace_shell->active != workspace_mode::designer)
    {
        return;
    }

    auto next = active_workspace_preferences();
    auto& docks = next.docks[static_cast<std::size_t>(next.active)];
    if (docks.collapsed(workspace_dock::inspector))
    {
        docks.toggle(workspace_dock::inspector);
        change_workspace(std::move(next));
    }

    if (creating)
    {
        restored_focus = control_action{control_kind::assets_search, "material-name"};
    }
}

/// @brief Preserve the original document when starting another authoring session.
void editor_view::impl::new_session()
{
    if (!workspace)
    {
        session().replace(new_document(), false);
        animations.forget(session().identity());
        return;
    }

    const auto candidate =
        path().parent_path() / ("untitled-" + std::to_string(next_document++) + ".xml");
    (void)workspace->create(candidate);
}

/// @brief Apply document ownership and persistence separately from element editing.
bool editor_view::impl::execute_document(control_kind kind)
{
    if (!workspace &&
        (kind == control_kind::cycle_document || kind == control_kind::close_document ||
         kind == control_kind::recover_document))
    {
        throw std::logic_error("This editor view has no document workspace");
    }

    switch (kind)
    {
        case control_kind::new_document:
            new_session();
            page = 0;
            break;
        case control_kind::save:
            if (workspace)
            {
                workspace->save();
            }
            else
            {
                save_document(path(), session().document(), sinks);
                session().mark_saved();
            }
            status = "Document saved";
            break;
        case control_kind::reopen:
            if (workspace)
            {
                workspace->reopen();
            }
            else
            {
                session().replace(open_document(path(), jobs, sinks), true);
            }
            page = 0;
            status = "Document reopened";
            break;
        case control_kind::cycle_document:
            workspace->cycle();
            page = 0;
            break;
        case control_kind::recover_document:
            status = workspace->recover() ? "Recovery restored; save to accept" : "No recovery";
            page = 0;
            break;
        case control_kind::close_document:
            if (workspace->size() > 1)
            {
                const auto closing = session().identity();
                workspace->close(workspace->active_id(), close_policy::preserve);
                animations.forget(closing);
                page = 0;
            }
            else
            {
                status = "Keep one document open; close the window to exit";
            }
            break;
        default:
            return false;
    }

    return true;
}

/// @brief Route ViewModel commands to the active panel and reveal its Designer dock when needed.
bool editor_view::impl::execute_view_model_action(const control_action& action)
{
    if (!workspace_shell || !view_models || action.kind != control_kind::view_model)
    {
        return false;
    }

    if (action.target == "dock-open" || action.target.starts_with("definition:"))
    {
        auto next = active_workspace_preferences();
        auto& docks = next.docks[static_cast<std::size_t>(next.active)];
        for (auto dock : {workspace_dock::bottom, workspace_dock::content})
        {
            if (docks.collapsed(dock))
            {
                docks.toggle(dock);
            }
        }

        change_workspace(std::move(next));
        if (action.target.starts_with("definition:"))
        {
            view_models->open({assets::parse_id(std::string_view{action.target}.substr(11)),
                               assets::asset_type::view_model});
        }

        view_models->docked = true;
    }
    else if (action.target == "widget-settings")
    {
        view_models->settings = !view_models->settings;
    }
    else
    {
        view_models->execute(action.target, session().identity());
    }

    return true;
}

/// @brief Apply compatibility controls after the specialized owners have had a chance to handle
/// them.
void editor_view::impl::execute_element_action(const control_action& action)
{
    switch (action.kind)
    {
        case control_kind::select:
            session().select(action.target);
            break;
        case control_kind::add_child:
            if (session().apply(edit_kind::add_child))
            {
                page = (session().document().elements.size() - 1) / hierarchy_page_size;
            }
            break;
        case control_kind::remove:
            (void)session().apply(edit_kind::remove);
            break;
        case control_kind::narrower:
            (void)session().apply(edit_kind::narrower);
            break;
        case control_kind::wider:
            (void)session().apply(edit_kind::wider);
            break;
        case control_kind::toggle_visible:
            (void)session().apply(edit_kind::toggle_visible);
            break;
        case control_kind::undo:
            (void)session().undo();
            break;
        case control_kind::redo:
            (void)session().redo();
            break;
        case control_kind::previous:
            if (page != 0)
            {
                --page;
            }
            break;
        case control_kind::next:
            ++page;
            break;
        case control_kind::cycle_tool:
            cycle_tool();
            break;
        case control_kind::none:
            break;
        default:
            throw std::invalid_argument("Unknown editor command");
    }
}

/// @brief Keep translation commands and focus scoped to their owning workspace.
bool editor_view::impl::execute_localization_action(const control_action& action)
{
    if (action.kind != control_kind::localization || !translations || !workspace_shell ||
        workspace_shell->active != workspace_mode::localization)
    {
        return false;
    }

    translations->execute(action.target);
    if (auto focus = translations->take_focus())
    {
        restored_focus = std::move(focus);
    }

    return true;
}

/// @brief Dispatch editor operations and preserve active state when persistence or editing fails.
void editor_view::impl::execute(const control_action& action)
{
    const diagnostics::operation_scope scope{sinks, {"editor.command", "editor"}};
    try
    {
        status.clear();
        if (workspace_shell && execute_workspace_shell(action))
        {
            return;
        }

        if (execute_view_model_action(action) || execute_localization_action(action))
        {
            return;
        }

        if (action.kind == control_kind::animation)
        {
            if (action.target == "maximize")
            {
                animations.toggle_maximized(session());
            }
            else
            {
                animations.execute(action.target, session());
            }

            return;
        }

        if (view_models && action.kind == control_kind::select)
        {
            view_models->settings = false;
        }

        if (assets && action.kind == control_kind::select)
        {
            assets->close_material_inspector();
        }

        if (workspace_shell && workspace_shell->active == workspace_mode::designer &&
            designer.execute(action, session(), status))
        {
            return;
        }

        if (action.kind == control_kind::flow_toggle && project_palettes)
        {
            project_palettes->visible = false;
        }

        if (flow && flow->execute(action, session()))
        {
            return;
        }

        if (execute_code_action(action))
        {
            return;
        }

        if (assets && assets->execute(action, workspace, jobs, sinks))
        {
            reveal_material_inspector(action);
            return;
        }

        if (execute_document(action.kind) || execute_inspector(action))
        {
            return;
        }

        execute_element_action(action);
    }
    catch (const std::exception& error)
    {
        diagnostics::write(sinks, diagnostics::log_level::warning, "editor", error.what());
        status =
            (action.kind == control_kind::workspace_shell &&
             action.target.starts_with("project-")) ||
                    action.kind == control_kind::animation ||
                    action.kind == control_kind::assets_open ||
                    action.kind == control_kind::assets_shader_select ||
                    (action.kind == control_kind::assets_content &&
                     (action.target == "open-project-code" || action.target == "open-widget-code" ||
                      action.target == "material/open-source" ||
                      action.target.starts_with("widget-script/")))
                ? error.what()
                : "Operation failed. See log.";
    }
}

/// @brief A failed final checkpoint retains every session and exposes an actionable status.
bool editor_view::preserve()
{
    try
    {
        std::exception_ptr failure;
        if (impl_->flow)
        {
            try
            {
                impl_->flow->checkpoint();
            }
            catch (...)
            {
                failure = std::current_exception();
            }
        }

        if (impl_->workspace)
        {
            try
            {
                impl_->workspace->checkpoint_all();
            }
            catch (...)
            {
                if (!failure)
                {
                    failure = std::current_exception();
                }
            }
        }

        if (failure)
        {
            std::rethrow_exception(failure);
        }
    }
    catch (const std::exception& error)
    {
        diagnostics::write(impl_->sinks, diagnostics::log_level::error, "editor.recovery",
                           error.what());
        impl_->status = "Recovery write failed. Save or fix storage before closing.";
        impl_->chrome.reset();
        return false;
    }

    try
    {
        impl_->checkpoint_workspace_selection();
        return true;
    }
    catch (const std::exception& error)
    {
        diagnostics::write(impl_->sinks, diagnostics::log_level::warning, "editor.workspace",
                           error.what());
        impl_->status = "Workspace preferences could not be saved.";
        impl_->chrome.reset();
        return true;
    }
}

/// @brief Periodic synchronous checkpointing cannot race document retirement.
void editor_view::autosave(std::chrono::steady_clock::time_point now)
{
    if (now >= impl_->next_autosave)
    {
        impl_->next_autosave = now + std::chrono::seconds{30};
        (void)preserve();
    }
}

} // namespace atlas::editor
