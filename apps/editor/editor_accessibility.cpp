/** @file @brief Native-free editor accessibility attachment and owner text resolution. */
#include "editor_view_state.hpp"
#include <algorithm>
#include <iterator>

namespace atlas::editor
{
namespace
{
/// @brief Keep pointer and reset events while an editor owns ordinary keyboard entry.
bool forward_during_edit(const input::event& event) noexcept
{
    return event.device.kind != input::device_kind::keyboard ||
           event.kind == input::event_kind::focus_lost ||
           event.kind == input::event_kind::source_reset;
}
} // namespace

/// @brief Attach the active window channel and an owner-only text resolver.
void editor_view::bind_accessibility(std::shared_ptr<accessibility::channel> source,
                                     ui::accessible_text resolve)
{
    impl_->accessibility_channel = std::move(source);
    impl_->focus_owner = 0;
    impl_->custom_accessible_text = static_cast<bool>(resolve);
    impl_->accessible_text = resolve ? std::move(resolve) : [](std::string_view key)
    {
        return std::string{key};
    };
    impl_->chrome.reset();
}

/// @brief Refresh physical screen origin and scale independently of viewport resizing.
void editor_view::accessibility_coordinates(ui::accessibility_view coordinates)
{
    impl_->accessibility_coordinates = coordinates;
}

/// @brief Prepare the view and theme before opening the accessibility frame.
void editor_view::impl::prepare_snapshot(ui::layout_rect bounds, float scale)
{
    if (assets && assets->poll(workspace, jobs, sinks))
    {
        chrome.reset();
    }

    if (assets && assets->poll_document_images(session(), jobs, sinks))
    {
        chrome.reset();
    }

    const bool timeline_visible = workspace_shell &&
                                  workspace_shell->active == workspace_mode::designer &&
                                  workspace_geometry.animations.height > 0.F && !project_modal();
    const bool animation_changed = animations.tick(session(), timeline_visible);
    const bool semantics_changed = workspace_shell &&
                                   workspace_shell->active == workspace_mode::accessibility &&
                                   semantic_workspace.observe(session());
    if (!chrome || bounds != viewport || scale != density || animation_changed || semantics_changed)
    {
        rebuild(bounds, scale);
    }

    refresh_theme();
}

/// @brief Forward pointer and shared navigation events while localization handles its own keys.
bool editor_view::impl::route_localization_input(std::span<const input::event>& events,
                                                 std::vector<input::event>& forwarded)
{
    if (!translations ||
        !translations->route(events, chrome->focused_action(), clipboard, forwarded))
    {
        return false;
    }

    events = forwarded;
    if (auto target = translations->take_focus())
    {
        restored_focus = std::move(target);
    }

    return true;
}

/// @brief Forward shared pointer events and give navigation keys to an active walkthrough.
bool editor_view::impl::route_inspection_input(std::span<const input::event>& events,
                                               std::vector<input::event>& forwarded)
{
    const bool replay = semantic_workspace.route(events, forwarded);
    if (replay)
    {
        events = forwarded;
    }

    const bool selected = !semantic_workspace.walking() && select_preview(events);
    return replay || selected;
}

/// @brief Retire the old chrome identities while retaining the window's focus owner.
bool editor_view::impl::rebuild_after_input(ui::layout_rect bounds, float scale,
                                            ui::accessibility_frame* frame, std::size_t checkpoint)
{
    if (frame)
    {
        focus_owner = frame->focus_owner();
    }

    rebuild(bounds, scale);
    if (!frame)
    {
        return true;
    }

    if (!frame->rollback(checkpoint))
    {
        return false;
    }

    frame->focus_owner(focus_owner);
    if (!chrome->begin_input({}))
    {
        return false;
    }

    const bool captured =
        frame->route(chrome->input()) && frame->capture(chrome->input(), accessible_text);
    return chrome->finish_input() && captured;
}

/// @brief Update layout for window changes, then route input and publish any resulting changes.
std::shared_ptr<const editor_frame> editor_view::snapshot(const window::window_state& state,
                                                          std::span<const input::event> events)
{
    const auto density = std::clamp(state.dpi_scale, 0.5f, 8.f);
    const ui::layout_rect bounds{0, 0, static_cast<float>(state.width) / density,
                                 static_cast<float>(state.height) / density};
    impl_->prepare_snapshot(bounds, density);

    std::optional<ui::accessibility_frame> accessibility;
    if (impl_->accessibility_channel)
    {
        accessibility.emplace(*impl_->accessibility_channel, impl_->accessibility_coordinates,
                              impl_->focus_owner);
    }

    auto* frame = accessibility ? &*accessibility : nullptr;
    const auto& preferences = impl_->workspace_shell;
    const auto mode = preferences ? preferences->active : workspace_mode::designer;
    const bool designer = mode == workspace_mode::designer;
    const bool inspecting = mode == workspace_mode::accessibility;
    std::vector<input::event> layout_events, designer_events;
    const bool project_build_changed = impl_->poll_project_build();
    const bool prompting = impl_->project_modal();
    const bool prompt_changed = prompting && impl_->route_project_prompt(events, layout_events);
    const bool layout_editing = !prompting && impl_->route_layout_input(events, layout_events);
    const bool isolated = prompting || layout_editing;
    if (isolated)
    {
        events = layout_events;
    }

    const bool designer_changed =
        !isolated && designer && preferences && impl_->designer_input(events, designer_events);
    if (!isolated && designer && preferences)
    {
        events = designer_events;
    }

    std::vector<input::event> inspection_events;
    const bool inspection_changed =
        !isolated && inspecting && impl_->route_inspection_input(events, inspection_events);

    const bool editing =
        !isolated &&
        ((impl_->view_models &&
          (mode == workspace_mode::view_models ||
           (designer && (impl_->view_models->docked || impl_->view_models->settings))) &&
          impl_->view_models->input(events)) ||
         (designer && ((impl_->project_palettes && impl_->project_palettes->input(events)) ||
                       impl_->theme_fields.input(events) ||
                       impl_->accessibility_fields.input(events, impl_->session()))) ||
         (inspecting && !impl_->semantic_workspace.walking() &&
          impl_->workspace_accessibility_fields.input(events, impl_->session())));
    std::vector<input::event> translation_events;
    const bool translating = !isolated && mode == workspace_mode::localization &&
                             impl_->route_localization_input(events, translation_events);
    const auto focus = impl_->chrome->focused_action();
    const bool searching = impl_->workspace_shell && impl_->assets && focus &&
                           focus->kind == control_kind::assets_search &&
                           impl_->assets->search_input(events, focus->target);
    std::vector<input::event> filtered;
    if (editing)
    {
        std::ranges::copy_if(events, std::back_inserter(filtered), forward_during_edit);
        events = filtered;
    }

    const bool preview_changed =
        !prompting && impl_->flow &&
        impl_->flow->pump_preview(events, density, frame, impl_->accessible_text);
    const auto checkpoint = frame ? frame->checkpoint() : 0;
    const bool changed = (!events.empty() || frame) && impl_->dispatch(events, frame);
    if ((!events.empty() || frame) && impl_->rejected_input)
    {
        return {};
    }

    // A runtime frame must not retire a chrome control between press and release.
    if (changed || (preview_changed && !impl_->chrome->input().captured().generation) || editing ||
        searching || layout_editing || prompt_changed || designer_changed ||
        project_build_changed || translating || inspection_changed)
    {
        if (!impl_->rebuild_after_input(bounds, density, frame, checkpoint))
        {
            return {};
        }
    }

    if (!frame)
    {
        return impl_->presentation();
    }

    if (!frame->publish())
    {
        return {};
    }

    impl_->focus_owner = frame->focus_owner();
    return impl_->presentation();
}
} // namespace atlas::editor
