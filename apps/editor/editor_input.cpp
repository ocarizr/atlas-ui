/** @file @brief Shared-window drag coordination over independently owned editor panels. */
#include "editor_view_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>

namespace atlas::editor
{
namespace
{
/// @brief Cleanup failures are diagnostic and cannot replace the original dispatch failure.
void cancel_drag(ui::drag_drop_session& drag, const diagnostics::services& sinks)
{
    if (!drag.cancel(ui::drag_cancel_reason::callback_failure))
    {
        diagnostics::write(sinks, diagnostics::log_level::warning, "editor.drag",
                           "Drag cancellation cleanup failed");
    }

    if (!drag.end_frame())
    {
        diagnostics::write(sinks, diagnostics::log_level::warning, "editor.drag",
                           "Drag frame was not open during cleanup");
    }
}

/// @brief Faulted authored panels retire only after their shared drag lease is released.
tool_input_result finish_panels(std::span<std::unique_ptr<tool_panel>* const> panels,
                                const diagnostics::services& sinks)
{
    tool_input_result result;
    bool failed = false;
    for (auto* panel : panels)
    {
        auto ready = (*panel)->finish_input();
        if (ready.status != input::input_status::ok || (*panel)->input().statistics().failed)
        {
            diagnostics::write(sinks, diagnostics::log_level::warning, "editor.tools",
                               "Tool input rejected");
            panel->reset();
            failed = true;
            result.changed = true;
            continue;
        }

        result.changed |= ready.changed;
        result.commands.insert(result.commands.end(),
                               std::make_move_iterator(ready.commands.begin()),
                               std::make_move_iterator(ready.commands.end()));
    }

    if (failed)
    {
        result.commands.clear();
    }

    return result;
}
} // namespace

/// @brief Retain chrome instead of copying its geometry for each pointer sample.
std::shared_ptr<const editor_frame> editor_view::impl::presentation()
{
    const auto feedback = drag.feedback();
    if (feedback.phase != ui::drag_phase::dragging && feedback.phase != ui::drag_phase::pending)
    {
        return chrome->packet();
    }

    auto frame = std::make_shared<editor_frame>();
    frame->base = chrome->packet();
    frame->viewport = frame->base->viewport;
    frame->atlas = frame->base->atlas;
    frame->drag = feedback;
    if (workspace_shell && workspace_shell->active == workspace_mode::designer)
    {
        frame->drag_message = designer.describe_drop(chrome->destination(feedback.candidate),
                                                     drag.offered_payload(), session());
        chrome->append_drag_message(*frame);
    }

    return frame;
}

/// @brief Native editor policies accept only their explicit stable-ID transfer types.
bool editor_view::impl::commit_drop(const ui::drop_request& request)
{
    if (!drag.can_commit(request.transfer))
    {
        return false;
    }

    const auto destination = chrome->destination(request.target);
    diagnostics::operation_measurement scope{sinks, {"editor.drag.commit", "editor"}};
    if (workspace_shell && workspace_shell->active == workspace_mode::designer &&
        (destination.kind == control_kind::select ||
         destination.kind == control_kind::designer_drop))
    {
        auto measured = designer.drop(destination, request, session(), status);
        if (!measured)
        {
            scope.fail();
        }

        return measured;
    }

    if (destination.kind == control_kind::select &&
        request.payload.type() == "atlas.editor.element" &&
        request.operation == ui::drag_operation::move)
    {
        auto measured = session().reparent(request.payload.text(), destination.target);
        if (!measured)
        {
            scope.fail();
        }

        return measured;
    }

    if (destination.kind == control_kind::drop_asset && assets &&
        request.payload.type() == "atlas.asset" && request.operation == ui::drag_operation::copy)
    {
        const auto id = assets::try_parse_id(request.payload.text());
        if (id.has_value() &&
            assets->drop(*id.value_if(), destination.target, session(), jobs, sinks))
        {
            return true;
        }

        status = "Drop rejected";
        diagnostics::write(sinks, diagnostics::log_level::warning, "editor.drag", status);
    }

    scope.fail();
    return false;
}

/// @brief Execute completed intents after all live input callbacks and transfers finish.
void editor_view::impl::execute_controls(std::span<const control_action> commands)
{
    for (const auto& command : commands)
    {
        if (command.kind == control_kind::drop_asset)
        {
            continue;
        }

        const auto owner = workspace ? workspace->active_id() : 0;
        const auto mode = workspace_shell ? workspace_shell->active : workspace_mode::designer;
        if (workspace_shell)
        {
            remember_workspace_selection();
            if (layout_popup != layout_menu::closed &&
                (command.kind != control_kind::workspace_shell ||
                 !command.target.starts_with("layout-")))
            {
                layout_popup = layout_menu::closed;
            }
        }

        execute(command);
        const bool document_changed = workspace && owner != workspace->active_id();
        if (document_changed || (workspace_shell && mode != workspace_shell->active))
        {
            designer.leave();
            preview_press.reset();
            if (workspace_shell)
            {
                restore_workspace_selection(document_changed);
            }

            break;
        }
    }
}

/// @brief Route Designer drafts and pick authored elements from the preview paint order.
bool editor_view::impl::designer_input(std::span<const input::event> events,
                                       std::vector<input::event>& forwarded)
{
    std::vector<input::event> remainder;
    const bool timeline_changed =
        animations.input(events, remainder, session(), density, clipboard);
    const bool changed = designer.input(remainder, forwarded, session(),
                                        workspace_geometry.hierarchy, density, status) ||
                         timeline_changed;
    return select_preview(forwarded) || changed;
}

/// @brief Map a completed preview click to its authored owner.
bool editor_view::impl::select_preview(std::span<const input::event> events)
{
    bool changed = false;
    for (const auto& event : events)
    {
        if (event.kind == input::event_kind::focus_lost ||
            event.kind == input::event_kind::source_reset ||
            event.kind == input::event_kind::pointer_cancel)
        {
            preview_press.reset();
        }

        if (event.kind != input::event_kind::control_changed ||
            event.device.kind != input::device_kind::pointer ||
            event.control != input::pointer_control::primary)
        {
            continue;
        }

        const ui::layout_point point{event.position.x / density, event.position.y / density};
        if (event.value.x > 0)
        {
            preview_press = chrome->in_preview(point) ? std::optional{event.device} : std::nullopt;
        }
        else if (std::exchange(preview_press, std::nullopt) == event.device &&
                 chrome->in_preview(point) && drag.feedback().phase == ui::drag_phase::idle)
        {
            const auto id = session().preview_owner(chrome->pick_preview(point));
            if (assets && assets->material_inspector_visible())
            {
                assets->close_material_inspector();
                changed = true;
            }

            if (session().selected() != id)
            {
                session().select(id);
                changed = true;
            }
        }
    }

    return changed;
}

/// @brief Keep domain leases and failure cleanup inside one bounded serial packet operation.
std::optional<bool> editor_view::impl::route_packets(std::span<const ui::input_event> packets,
                                                     std::span<ui::input_session* const> views,
                                                     ui::accessibility_frame* accessibility)
{
    bool changed = false;
    if (accessibility)
    {
        for (auto* view : views)
        {
            accessibility->route(*view);
        }
    }

    if (!drag.begin_frame(++input_frame, views))
    {
        return {};
    }

    for (const auto& packet : packets)
    {
        if (!drag.process(packet))
        {
            if (!drag.status())
            {
                cancel_drag(drag, sinks);
                return {};
            }

            for (auto* view : views)
            {
                const auto owner = accessibility ? accessibility->focus_owner() : focus_owner;
                const bool keyboard = packet.kind == ui::input_kind::key_down ||
                                      packet.kind == ui::input_kind::key_up ||
                                      packet.kind == ui::input_kind::action;
                if (keyboard &&
                    ((owner && view->session_id() != owner) || (!owner && view != views.back())))
                {
                    continue;
                }

                if (!view->process_more(std::span{&packet, 1}))
                {
                    cancel_drag(drag, sinks);
                    return {};
                }
            }
        }
    }

    if (const auto request = drag.pending_drop())
    {
        const auto previous_status = status;
        const bool committed = commit_drop(*request);
        changed |= committed || status != previous_status;
        if (!drag.resolve(request->transfer, committed))
        {
            cancel_drag(drag, sinks);
            return {};
        }
    }

    if (!drag.end_frame())
    {
        return {};
    }

    if (accessibility)
    {
        for (auto* view : views)
        {
            accessibility->capture(*view, accessible_text);
        }
    }

    return changed;
}

/// @brief Route once through the window domain; normal packets keep their previous view routing.
bool editor_view::impl::dispatch(std::span<const input::event> events,
                                 ui::accessibility_frame* accessibility)
{
    diagnostics::operation_measurement scope{sinks, {"editor.input", "editor"}};
    rejected_input = false;
    const auto packets = chrome->begin_input(events);
    if (!packets)
    {
        rejected_input = true;
        status = "Editor input batch rejected";
        diagnostics::write(sinks, diagnostics::log_level::warning, "editor.input", status);
        scope.fail();
        return true;
    }

    const auto previous_focus = workspace_shell ? chrome->focused_action() : std::nullopt;
    std::vector<ui::input_session*> views{&chrome->input()};
    std::vector<std::unique_ptr<tool_panel>*> panels;
    std::vector<tool_command_phase> phases;
    // Reserve before opening an input session so cleanup registration cannot fail mid-admission.
    views.reserve(3);
    panels.reserve(2);
    phases.reserve(2);
    bool changed = false;
    bool rejected = false;
    const auto admit = [&](std::unique_ptr<tool_panel>& panel)
    {
        auto phase = panel->begin_input(!events.empty() ||
                                        (accessibility && !accessibility->requests().empty()));
        if (!phase || panel->input().statistics().failed)
        {
            diagnostics::write(sinks, diagnostics::log_level::warning, "editor.tools",
                               "Panel input failed");
            panel.reset();
            rejected = true;
            changed = true;
            scope.fail();
            return;
        }

        phases.push_back(std::move(*phase));
        views.push_back(&panel->input());
        panels.push_back(&panel);
    };
    if (!project_modal() && shell_visible && shell && !(flow && flow->visible))
    {
        admit(shell);
    }

    if (!project_modal() && active_tool && !(assets && assets->visible) && !(flow && flow->visible))
    {
        admit(active_tool);
    }

    // Native chrome is the topmost control layer over authored tools.
    std::rotate(views.begin(), views.begin() + 1, views.end());
    const auto routed = route_packets(*packets, views, accessibility);
    changed |= routed.value_or(true);

    auto commands = chrome->input().statistics().failed ? std::nullopt : chrome->finish_input();

    if (!routed || !commands || chrome->input().statistics().failed)
    {
        // A shared gesture failed. Retire every participant after releasing the drag lease.
        for (auto* panel : panels)
        {
            panel->reset();
        }

        scope.fail();
        return true;
    }

    auto result = finish_panels(panels, sinks);
    if (rejected)
    {
        result.commands.clear();
    }

    changed |= result.changed;
    if (workspace_shell && previous_focus != chrome->focused_action())
    {
        changed |= std::ranges::any_of(events,
                                       [](const auto& event)
                                       {
                                           return event.device.kind == input::device_kind::keyboard;
                                       }) ||
                   (accessibility && !accessibility->requests().empty());
    }

    commands->insert(commands->end(), std::make_move_iterator(result.commands.begin()),
                     std::make_move_iterator(result.commands.end()));
    const bool dragging = drag.feedback().phase != ui::drag_phase::idle;
    changed |=
        !project_modal() && !dragging && flow && flow->visible && flow->input(events, density);
    changed |= !workspace_shell && !dragging && !(flow && flow->visible) && assets &&
               assets->visible && assets->keyboard(events);
    execute_controls(*commands);
    return changed || !commands->empty();
}
} // namespace atlas::editor
