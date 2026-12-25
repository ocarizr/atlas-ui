/** @file @brief Named layout commands and their in-editor picker. */
#include "editor_view_state.hpp"
#include <algorithm>
#include <iterator>

namespace atlas::editor
{
namespace
{
constexpr auto ribbon_command = control_kind::workspace_shell; ///< Own layout-only actions.
constexpr float entry_height = 24; ///< Shared hit size of the View ribbon.
constexpr float entry_pitch = 28;  ///< Hit size with a small separating margin.

/// @brief Ignore surrounding ASCII spaces while preserving names as authored.
std::string_view trimmed(std::string_view name)
{
    const auto first = name.find_first_not_of(' ');
    return first == std::string_view::npos
               ? std::string_view{}
               : name.substr(first, name.find_last_not_of(' ') - first + 1);
}

/// @brief Build one keyboard and pointer target with the same theme as ribbon commands.
void append_entry(panel_plan& plan, ui::layout_rect bounds, std::string name, std::string target,
                  bool enabled = true, std::optional<std::string_view> caption = {},
                  std::string help = {})
{
    plan.controls.push_back({.bounds = bounds,
                             .color = {0.14F, 0.21F, 0.30F, 1},
                             .label = std::move(name),
                             .action = {ribbon_command, std::move(target)},
                             .help = std::move(help),
                             .enabled = enabled,
                             .display_label = caption});
}
} // namespace

/// @brief Dismiss the transient interaction without mutating preferences.
void editor_view::impl::close_layout_menu()
{
    const auto opener = layout_popup == layout_menu::load ? "layout-load" : "layout-save";
    layout_popup = layout_menu::closed;
    restored_focus = control_action{ribbon_command, opener};
}

/// @brief Apply or replace only an arrangement belonging to the current workspace.
void editor_view::impl::execute_layout_command(std::string_view target)
{
    const auto& state = active_workspace_preferences();
    if (state.ribbon != 3 || state.ribbon_collapsed)
    {
        status = "Layout commands require the View ribbon";
        return;
    }

    const auto index = static_cast<std::size_t>(state.active);
    const auto& presets = state.layouts(index);
    if (target == "layout-cancel" ||
        (target == "layout-load" && layout_popup == layout_menu::load) ||
        (target == "layout-save" &&
         (layout_popup == layout_menu::save || layout_popup == layout_menu::replace)))
    {
        close_layout_menu();
    }
    else if (target == "layout-load")
    {
        layout_popup = layout_menu::load;
        layout_offset = 0;
        if (!presets.empty())
        {
            restored_focus = control_action{ribbon_command, "layout-use:" + presets.begin()->first};
        }
    }
    else if (target == "layout-save")
    {
        layout_popup = layout_menu::save;
        layout_name.clear();
        restored_focus = control_action{ribbon_command, "layout-name"};
    }
    else if (layout_popup == layout_menu::load)
    {
        if (target == "layout-next" && layout_offset + layout_rows < presets.size())
        {
            layout_offset += layout_rows;
        }
        else if (target == "layout-previous")
        {
            layout_offset -= std::min(layout_offset, layout_rows);
        }
        else if (target.starts_with("layout-use:"))
        {
            const auto found = presets.find(target.substr(std::string_view{"layout-use:"}.size()));
            if (found == presets.end())
            {
                status = "The selected layout is unavailable";
                return;
            }

            auto next = state;
            next.docks[index] = found->second;
            if (!change_workspace(std::move(next)))
            {
                return;
            }

            close_layout_menu();
            return;
        }

        if (layout_offset < presets.size())
        {
            const auto item =
                std::next(presets.begin(), static_cast<std::ptrdiff_t>(layout_offset));
            restored_focus = control_action{ribbon_command, "layout-use:" + item->first};
        }
    }
    else if ((target == "layout-commit" && layout_popup == layout_menu::save) ||
             (target == "layout-replace" && layout_popup == layout_menu::replace))
    {
        const auto name = trimmed(layout_name.value());
        if (name.empty())
        {
            return;
        }

        if (layout_popup == layout_menu::save && presets.contains(name))
        {
            layout_popup = layout_menu::replace;
            restored_focus = control_action{ribbon_command, "layout-cancel"};
            return;
        }

        auto next = state;
        next.layouts(index).insert_or_assign(std::string{name}, next.docks[index]);
        if (!change_workspace(std::move(next)))
        {
            return;
        }

        close_layout_menu();
    }
}

/// @brief Consume committed name text and Escape before the active document receives input.
bool editor_view::impl::route_layout_input(std::span<const input::event> events,
                                           std::vector<input::event>& forwarded)
{
    if (layout_popup == layout_menu::closed || events.empty())
    {
        return false;
    }

    const auto focus = chrome->focused_action();
    const bool typing = layout_popup == layout_menu::save && focus &&
                        focus->kind == ribbon_command && focus->target == "layout-name";
    for (const auto& event : events)
    {
        const auto key = static_cast<input::key>(event.control);
        const bool keyboard = event.kind == input::event_kind::control_changed &&
                              event.device.kind == input::device_kind::keyboard;
        if (keyboard && key == input::key::escape)
        {
            if (event.value.x != 0 && layout_popup != layout_menu::closed)
            {
                close_layout_menu();
            }
        }
        else if (typing && layout_popup == layout_menu::save &&
                 event.kind == input::event_kind::text_input)
        {
            (void)layout_name.append(static_cast<char32_t>(event.control));
        }
        else if (typing && keyboard && key != input::key::tab && key != input::key::shift)
        {
            if (event.value.x != 0 && layout_popup == layout_menu::save)
            {
                if (key == input::key::backspace)
                {
                    layout_name.backspace();
                }
                else if (key == input::key::enter)
                {
                    execute({ribbon_command, "layout-commit"});
                }
            }
        }
        else if (event.kind != input::event_kind::text_input)
        {
            forwarded.push_back(event);
        }
    }

    return true;
}

/// @brief Show saved presets below their trigger, with bounded pages for small viewports.
float editor_view::impl::compose_layout_menu(panel_plan& plan, ui::layout_rect bounds, float top)
{
    if (layout_popup == layout_menu::closed)
    {
        return top;
    }

    const auto trigger = layout_popup == layout_menu::load ? "layout-load" : "layout-save";
    const auto anchor = std::ranges::find_if(plan.controls,
                                             [trigger](const control& item)
                                             {
                                                 return item.action.target == trigger;
                                             });
    if (anchor == plan.controls.end())
    {
        return top;
    }

    const auto width = std::min(300.F, std::max(1.F, bounds.width - 16.F));
    ui::layout_rect row{std::min(anchor->bounds.x, bounds.width - width - 8.F), top, width,
                        entry_height};
    const auto append = [&](std::string name, std::string target, bool enabled = true,
                            std::optional<std::string_view> caption = {}, std::string help = {})
    {
        append_entry(plan, row, std::move(name), std::move(target), enabled, caption,
                     std::move(help));
        row.y += entry_pitch;
    };
    if (layout_popup == layout_menu::save)
    {
        const auto name = layout_name.value();
        append("Layout name", "layout-name", true, name.empty() ? "Type a layout name" : name,
               std::string{name});
        append("Save Layout", "layout-commit", !trimmed(name).empty());
        append("Cancel", "layout-cancel");
    }
    else if (layout_popup == layout_menu::replace)
    {
        append("Replace the saved layout " + std::string{trimmed(layout_name.value())} + "?",
               "layout-confirmation", false);
        append("Replace Layout", "layout-replace");
        append("Cancel", "layout-cancel");
    }
    else
    {
        const auto& state = active_workspace_preferences();
        const auto& presets = state.layouts(static_cast<std::size_t>(state.active));
        if (presets.empty())
        {
            append("No saved layouts", "layout-empty", false);
            return row.y;
        }

        layout_rows = static_cast<std::size_t>(
            std::clamp((bounds.height - top - 120.F) / entry_pitch, 1.F, 6.F));
        layout_offset = std::min(layout_offset, presets.size() - 1);
        auto item = std::next(presets.begin(), static_cast<std::ptrdiff_t>(layout_offset));
        for (std::size_t entry = 0; entry < layout_rows && item != presets.end(); ++entry, ++item)
        {
            append(item->first, "layout-use:" + item->first);
        }

        if (presets.size() > layout_rows || layout_offset != 0)
        {
            auto previous = row;
            previous.width = std::max(1.F, (row.width - 4.F) * 0.5F);
            append_entry(plan, previous, "Previous layouts", "layout-previous", layout_offset > 0);
            row.x += previous.width + 4.F;
            row.width = previous.width;
            append("More layouts", "layout-next", item != presets.end());
        }
    }

    return row.y;
}
} // namespace atlas::editor
