/** @file @brief Project creation in the editor's shared panel, input and palette system. */
#include "editor_text_field.hpp"
#include "editor_view_state.hpp"
#include "project_commands.hpp"
#include <algorithm>

namespace atlas::editor
{
namespace
{
constexpr auto command = control_kind::workspace_shell; ///< Route via normal editor commands.
constexpr ui::rgba opaque{0, 0, 0, 1}; ///< Resolved from the shared chrome palette.
constexpr ui::rgba clear{};            ///< Text-only surface.

/// @brief Convert between UTF-8 authoring fields and native filesystem paths without ANSI
/// conversion.
std::filesystem::path field_path(std::string_view value)
{
    return std::filesystem::path{std::u8string(value.begin(), value.end())};
}

/// @brief Use UTF-8 for every shaped label, including non-ASCII user directory names.
std::string caption(const std::filesystem::path& path)
{
    const auto bytes = path.u8string();
    return {bytes.begin(), bytes.end()};
}

/// @brief Refresh the preview independently of validation so a collision remains identifiable.
void validate(project_prompt_state& draft)
{
    const auto parent = field_path(draft.location.value());
    const auto name = field_path(draft.name.value());
    draft.validation = project_destination_error(parent, name);
    draft.destination = !name.empty() && name == name.filename() && parent.is_absolute()
                            ? (parent / name).lexically_normal()
                            : std::filesystem::path{};
}

} // namespace

/// @brief Keep long paths bounded for text shaping while showing the folder being created.
std::string path_excerpt(std::string value, std::size_t budget)
{
    if (value.size() <= budget)
    {
        return value;
    }

    auto left = budget / 3;
    auto right = value.size() - (budget - left);
    const auto continuation = [&](std::size_t index)
    {
        return (static_cast<unsigned char>(value[index]) & 0xc0U) == 0x80U;
    };
    while (left && continuation(left))
    {
        --left;
    }

    while (right < value.size() && continuation(right))
    {
        ++right;
    }

    return value.substr(0, left) + "\u2026" + value.substr(right);
}

/// @brief Keep the draft live on cancellation of Browse, invalid input or a failed creation.
void editor_view::impl::project_prompt_command(std::string_view target)
{
    if (target == "project-new" && projects.create && !project_prompt)
    {
        project_prompt_state draft;
        if (!admit_field(draft.location.begin(caption(default_project_location())), status))
        {
            return;
        }

        validate(draft);
        project_prompt.emplace(std::move(draft));
        restored_focus = control_action{command, "prompt-name"};
        return;
    }

    if (!project_prompt)
    {
        return;
    }

    auto& draft = *project_prompt;
    if (target == "prompt-browse")
    {
        if (const auto chosen = browse_project_location(field_path(draft.location.value())))
        {
            if (admit_field(draft.location.begin(caption(*chosen)), draft.message))
            {
                draft.message.clear();
                validate(draft);
            }
        }

        restored_focus = control_action{command, "prompt-location"};
        return;
    }

    if (target == "prompt-create")
    {
        validate(draft);
        if (!draft.validation.empty())
        {
            return;
        }

        try
        {
            projects.create(draft.destination);
        }
        catch (const std::exception& error)
        {
            draft.message = error.what();
            return;
        }
    }
    else if (target != "prompt-cancel")
    {
        if (target == "prompt-name" || target == "prompt-location")
        {
            restored_focus = control_action{command, std::string{target}};
        }

        return;
    }

    project_prompt.reset();
    restored_focus = control_action{command, "project-new"};
}

/// @brief Resolve the focused field from the modal that owns the input tree.
input::text_entry* editor_view::impl::focused_project_field()
{
    const auto focus = chrome->focused_action();
    if (!focus)
    {
        return nullptr;
    }

    if (project_settings)
    {
        return project_settings_field(focus->target);
    }

    if (project_prompt && focus->target == "prompt-name")
    {
        return &project_prompt->name;
    }

    return project_prompt && focus->target == "prompt-location" ? &project_prompt->location
                                                                : nullptr;
}

/// @brief Send tab and pointer events through the same focus tree as the workspace ribbon.
bool editor_view::impl::route_project_prompt(std::span<const input::event> events,
                                             std::vector<input::event>& forwarded)
{
    if (events.empty())
    {
        return false;
    }

    auto* settings = project_settings ? &*project_settings : nullptr;
    auto* prompt = project_prompt ? &*project_prompt : nullptr;
    if (!settings && !prompt)
    {
        return false;
    }

    auto& message = settings ? settings->message : prompt->message;
    auto& shift = settings ? settings->shift : prompt->shift;
    auto& control = settings ? settings->control : prompt->control;
    auto* field = focused_project_field();

    bool edited = false;
    for (const auto& event : events)
    {
        if (event.kind == input::event_kind::text_input)
        {
            if (field && !control)
            {
                message.clear();
                edited |= field->append(static_cast<char32_t>(event.control));
            }

            continue;
        }

        if (event.kind == input::event_kind::focus_lost ||
            event.kind == input::event_kind::source_reset)
        {
            shift = control = false;
        }

        if (settings && event.kind == input::event_kind::pointer_scroll)
        {
            project_settings_command(event.value.y > 0 ? "settings-up" : "settings-down");
            edited = true;
            continue;
        }

        if (event.kind != input::event_kind::control_changed ||
            event.device.kind != input::device_kind::keyboard)
        {
            forwarded.push_back(event);
            continue;
        }

        const auto key = static_cast<input::key>(event.control);
        const bool down = event.value.x != 0;
        if (key == input::key::control)
        {
            control = down;
        }

        if (key == input::key::shift)
        {
            shift = down;
        }

        if (down && (key == input::key::escape || (key == input::key::enter && field)))
        {
            const bool cancel = key == input::key::escape;
            execute_project_ribbon_command(settings ? (cancel ? "settings-close" : "settings-save")
                                                    : (cancel ? "prompt-cancel" : "prompt-create"));
            forwarded.clear();
            return true;
        }

        if (field && key != input::key::tab && key != input::key::shift)
        {
            if (down)
            {
                std::string result;
                if (edit_field_key(*field, key, control, shift, clipboard, result))
                {
                    message = std::move(result);
                    edited = true;
                }
            }
        }
        else
        {
            forwarded.push_back(event);
        }
    }

    if (edited && project_prompt)
    {
        validate(*project_prompt);
    }

    return edited;
}

/// @brief Compose a centered stone panel in the active editor; only its fields own input.
void editor_view::impl::compose_project_prompt(panel_plan& plan, ui::layout_rect area)
{
    for (auto& control : plan.controls)
    {
        if (control.action.kind != control_kind::none && control.color_key.empty())
        {
            control.color_key = "control";
        }

        control.action = {};
    }

    plan.tool = ui::paint_snapshot{};
    const float w = std::max(1.F, std::min(584.F, area.width - 24.F));
    const float h = std::min(304.F, area.height);
    const float x = area.x + (area.width - w) / 2;
    const float y = area.y + (area.height - h) / 2;
    const float step = std::min(1.F, h / 304.F);
    const float left = x + 12, width = std::max(1.F, w - 24);
    const auto row = [&](float offset, float height)
    {
        return ui::layout_rect{left, y + offset * step, width, height * step};
    };
    plan.stone_frames.push_back({x, y, w, h});
    plan.controls.push_back(
        {.bounds = {x, y, w, h}, .color = opaque, .label = {}, .color_key = "surface"});
    const auto label =
        [&](float top, float height, std::string text, bool heading = false, bool wrap = false)
    {
        plan.controls.push_back({.bounds = row(top, height),
                                 .color = clear,
                                 .label = std::move(text),
                                 .role = accessibility::role::text,
                                 .wrap = wrap,
                                 .heading = heading});
    };
    auto& draft = *project_prompt;
    const auto focus = restored_focus ? restored_focus
                       : chrome       ? chrome->focused_action()
                                      : std::nullopt;
    const auto edit = [&](ui::layout_rect bounds, std::string name, std::string target,
                          const input::text_entry& entry, std::string& shown)
    {
        shown = path_excerpt(focus && focus->target == target ? editor_field_caption(entry)
                                                              : std::string{entry.value()},
                             static_cast<std::size_t>(std::max(12.F, (bounds.width - 12) / 8.F)));
        plan.controls.push_back({.bounds = bounds,
                                 .color = opaque,
                                 .label = std::move(name),
                                 .action = {command, std::move(target)},
                                 .help = std::string{entry.value()},
                                 .display_label = shown});
    };
    label(6, 26, "New Project", true);
    label(39, 21, "Project name");
    plan.controls.back().role = accessibility::role::group;
    edit(row(61, 26), "Project name", "prompt-name", draft.name, draft.name_caption);
    label(95, 21, "Location");
    plan.controls.back().role = accessibility::role::group;
    auto location = row(117, 26);
    const float browse = std::min(88.F, width / 3);
    location.width = std::max(1.F, width - browse - 6);
    edit(location, "Location", "prompt-location", draft.location, draft.location_caption);
    plan.controls.push_back({.bounds = {left + width - browse, location.y, browse, location.height},
                             .color = opaque,
                             .label = "Browse...",
                             .action = {command, "prompt-browse"}});
    label(154, 21, "Project folder");
    label(176, 48,
          path_excerpt(caption(draft.destination),
                       static_cast<std::size_t>(std::max(20.F, width / 8.F * 2))),
          false, true);
    label(227, 36, draft.message.empty() ? draft.validation : draft.message, false, true);
    const auto buttons = row(266, 26);
    const auto cancel = std::min(84.F, width / 3);
    const auto create = std::clamp(width - cancel - 6, 1.F, 138.F);
    plan.controls.push_back(
        {.bounds = {left + width - cancel - create - 6, buttons.y, create, buttons.height},
         .color = opaque,
         .label = "Create Project",
         .action = {command, "prompt-create"},
         .color_key = draft.validation.empty() ? "accent" : "surface",
         .help = draft.validation,
         .enabled = draft.validation.empty()});
    plan.controls.push_back({.bounds = {left + width - cancel, buttons.y, cancel, buttons.height},
                             .color = opaque,
                             .label = "Cancel",
                             .action = {command, "prompt-cancel"}});
}
} // namespace atlas::editor
