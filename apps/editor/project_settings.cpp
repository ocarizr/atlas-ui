/** @file @brief Themed editor modal for project-owned build and export settings. */
#include "editor_text_field.hpp"
#include "editor_view_state.hpp"
#include "project_commands.hpp"
#include <algorithm>
#include <chrono>

namespace atlas::editor
{
namespace
{
/// @brief Route settings controls through the workspace shell.
constexpr auto command = control_kind::workspace_shell;
/// @brief Resolve opaque controls using the active theme.
constexpr ui::rgba opaque{0, 0, 0, 1};
/// @brief Map editable control targets to their draft fields.
constexpr std::array<std::string_view, 5> fields{"settings-name", "settings-version",
                                                 "settings-destination", "settings-runtime",
                                                 "settings-icon"};
/// @brief Use runtime kit profile names in display order.
constexpr std::array<std::string_view, 3> profiles{"debug", "test", "shipping"};

/// @brief Preserve native paths as UTF-8 in the themed form.
std::string caption(const std::filesystem::path& path)
{
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

/// @brief Convert the draft's UTF-8 path without using the Windows code page.
std::filesystem::path path_field(const input::text_entry& entry)
{
    const auto value = entry.value();
    return std::filesystem::path{std::u8string(value.begin(), value.end())};
}

/// @brief Capture authored fields while retaining the selected profile and Flow.
project_package_settings read_settings(const project_settings_state& state)
{
    auto value = state.data.values;
    value.launch.name = state.fields[0].value();
    value.launch.version = state.fields[1].value();
    value.destination = path_field(state.fields[2]);
    value.runtime = path_field(state.fields[3]);
    value.icon = path_field(state.fields[4]);
    return value;
}

/// @brief Panel geometry shared by the visible settings rows.
struct settings_rows
{
    float left;          ///< Left edge of the settings labels.
    float top;           ///< Top edge of the header.
    float width;         ///< Available label and control width.
    float scale;         ///< Vertical scale for short viewports.
    std::size_t visible; ///< Number of rows on this page.
};

/// @brief Draw the current page of setting rows with the common form controls.
void append_settings_rows(settings_rows content, project_settings_state& state,
                          const std::optional<control_action>& focus, panel_plan& plan,
                          bool encryption_available, const auto& label, const auto& button)
{
    const auto [left, y, width, step, visible] = content;
    constexpr float stride = 40;
    constexpr std::array names{
        "Project name",       "Version",     "Build profile",   "Startup Flow",
        "Destination folder", "Runtime kit", "Executable icon", "Encryption"};
    constexpr std::array field_index{0U, 1U, 0U, 0U, 2U, 3U, 4U, 0U};
    for (std::size_t i = state.row; i < state.row + visible; ++i)
    {
        const auto top = y + (40 + stride * static_cast<float>(i - state.row)) * step;
        auto value = ui::layout_rect{left + width * 0.29F, top, width * 0.71F, 29 * step};
        label({left, top, width * 0.28F, value.height}, names[i]);
        if (i == 2)
        {
            constexpr std::array titles{"Debug", "Test", "Shipping"};
            for (std::size_t p = 0; p < profiles.size(); ++p)
            {
                const float segment = value.width / 3;
                button(
                    {value.x + segment * static_cast<float>(p), top, segment * 0.97F, value.height},
                    titles[p], "settings-profile-" + std::string{profiles[p]},
                    state.data.values.profile == profiles[p] ? "accent" : "control");
            }
        }
        else if (i == 3)
        {
            const auto& flows = state.data.flows;
            const auto selected =
                std::ranges::find_if(flows,
                                     [&](const auto& entry)
                                     {
                                         return entry.first == state.data.values.launch.flow;
                                     });
            auto text = selected == flows.end() ? "Select a startup Flow" : selected->second;
            if (flows.size() > 1)
            {
                button(value, std::move(text), "settings-flow");
            }
            else
            {
                label(value, std::move(text));
            }
        }
        else if (i == 7)
        {
            button(value, "Bundle Encryption...", "settings-encryption", "control",
                   bool(encryption_available));
        }
        else
        {
            plan.controls.back().role = accessibility::role::group;
            const auto field = field_index[i];
            const auto target = std::string{fields[field]};
            const auto& entry = state.fields[field];
            auto browse_button = ui::layout_rect{};
            if (i >= 4)
            {
                const auto browse = value.width * 0.24F;
                browse_button = {value.x + value.width - browse, top, browse, value.height};
                value.width *= 0.74F;
            }

            const auto shown = focus && focus->target == target ? editor_field_caption(entry)
                                                                : std::string{entry.value()};
            state.captions[field] = path_excerpt(
                shown, static_cast<std::size_t>(std::max(8.F, (value.width - 12.F) / 8.F)));
            plan.controls.push_back({.bounds = value,
                                     .color = opaque,
                                     .label = names[i],
                                     .action = {command, target},
                                     .help = std::string{entry.value()},
                                     .enabled = !state.pending.valid(),
                                     .display_label = state.captions[field]});
            if (i >= 4)
            {
                button(browse_button, "Browse...",
                       "settings-browse-" + target.substr(std::string_view{"settings-"}.size()));
                plan.controls.back().help = names[i];
            }
        }
    }
}
} // namespace

/// @brief Resolve text controls to the current modal draft.
input::text_entry* editor_view::impl::project_settings_field(std::string_view target)
{
    const auto found = std::ranges::find(fields, target);
    return !project_settings || found == fields.end()
               ? nullptr
               : &project_settings->fields[found - fields.begin()];
}

/// @brief Apply one modal intent and keep its draft available after recoverable errors.
void editor_view::impl::project_settings_command(std::string_view target)
{
    if (target == "project-settings")
    {
        auto data = projects.settings.load();
        auto& state = project_settings.emplace();
        state.data = std::move(data);
        const auto& value = state.data.values;
        state.fields[0].begin(value.launch.name);
        state.fields[1].begin(value.launch.version);
        state.fields[2].begin(caption(value.destination));
        state.fields[3].begin(caption(value.runtime));
        state.fields[4].begin(caption(value.icon));
        restored_focus = control_action{command, "settings-name"};
        return;
    }

    if (!project_settings || project_settings->pending.valid())
    {
        return;
    }

    if (target == "settings-close")
    {
        project_settings.reset();
        restored_focus = control_action{command, "project-settings"};
        return;
    }

    auto& state = *project_settings;
    constexpr std::string_view browse = "settings-browse-";
    constexpr std::string_view profile = "settings-profile-";
    try
    {
        if (target.starts_with(browse))
        {
            const auto field = "settings-" + std::string{target.substr(browse.size())};
            auto& text = *project_settings_field(field);
            const auto path = field == "settings-icon" ? choose_project_icon()
                                                       : browse_project_location(path_field(text));
            if (path)
            {
                text.begin(caption(*path));
            }

            restored_focus = control_action{command, field};
        }
        else if (target.starts_with(profile))
        {
            state.data.values.profile = target.substr(profile.size());
        }
        else if (target == "settings-flow" && !state.data.flows.empty())
        {
            const auto& flows = state.data.flows;
            const auto current = std::ranges::find(flows, state.data.values.launch.flow,
                                                   &decltype(state.data.flows)::value_type::first);
            const auto next =
                current == flows.end()
                    ? 0U
                    : (static_cast<std::size_t>(current - flows.begin()) + 1) % flows.size();
            state.data.values.launch.flow = flows[next].first;
        }
        else if (target == "settings-encryption")
        {
            projects.settings.encryption();
        }
        else if (target == "settings-save")
        {
            projects.settings.save(read_settings(state));
            state.message = "Project settings saved.";
        }
        else if (target == "settings-export")
        {
            auto values = read_settings(state);
            projects.settings.save(values);
            state.pending = projects.settings.export_game(std::move(values));
            state.message = "Cooking content and assembling the package...";
        }
        else if (target == "settings-up" && state.row)
        {
            --state.row;
        }
        else if (target == "settings-down" && state.row < 7)
        {
            ++state.row;
        }
    }
    catch (const std::exception& error)
    {
        state.message = error.what();
    }
}

/// @brief Collect a completed export and restore focus on the editor thread.
bool editor_view::impl::poll_project_settings()
{
    if (!project_settings || !project_settings->pending.valid() ||
        project_settings->pending.wait_for(std::chrono::seconds{0}) != std::future_status::ready)
    {
        return false;
    }

    try
    {
        project_settings->message =
            "Package created in " + caption(project_settings->pending.get());
    }
    catch (const std::exception& error)
    {
        project_settings->message = error.what();
    }

    restored_focus = control_action{command, "settings-export"};
    return true;
}

/// @brief Arrange themed controls and keep the action footer visible on short viewports.
void editor_view::impl::compose_project_settings(panel_plan& plan, ui::layout_rect area)
{
    for (auto& item : plan.controls)
    {
        item.action = {};
    }

    auto& state = *project_settings;
    const bool editable = !state.pending.valid();
    constexpr float stride = 40;
    constexpr std::size_t rows = 8;
    const float w = std::max(1.F, std::min(680.F, area.width - 24.F));
    const float h = std::min(432.F, area.height);
    const float x = area.x + (area.width - w) / 2;
    const float y = area.y + (area.height - h) / 2;
    const float step = std::clamp(h / 160.F, 0.01F, 1.F);
    const float pad = std::min(16.F, w / 8.F);
    const float left = x + pad, width = std::max(1.F, w - pad * 2);
    const auto visible = static_cast<std::size_t>(
        std::clamp((h - 106.F * step) / (stride * step), 1.F, static_cast<float>(rows)));
    state.row = std::min(state.row, rows - visible);
    plan.stone_frames.push_back({x, y, w, h});
    plan.controls.push_back(
        {.bounds = {x, y, w, h}, .color = opaque, .label = {}, .color_key = "surface"});
    const auto label = [&](ui::layout_rect bounds, std::string text, bool heading = false)
    {
        plan.controls.push_back({.bounds = bounds,
                                 .color = {},
                                 .label = std::move(text),
                                 .role = accessibility::role::text,
                                 .wrap = !heading,
                                 .heading = heading});
    };
    const auto button = [&](ui::layout_rect bounds, std::string text, std::string target,
                            std::string_view color = "control", bool enabled = true)
    {
        plan.controls.push_back({.bounds = bounds,
                                 .color = opaque,
                                 .label = std::move(text),
                                 .action = {command, std::move(target)},
                                 .color_key = color,
                                 .enabled = editable && enabled});
    };
    label({left, y + 8 * step, width * 0.62F, 24 * step}, "Project Settings", true);
    if (visible < rows)
    {
        button({left + width * 0.64F, y + 8 * step, width * 0.16F, 24 * step}, "Up", "settings-up",
               "control", state.row > 0);
        button({left + width * 0.82F, y + 8 * step, width * 0.18F, 24 * step}, "Down",
               "settings-down", "control", state.row + visible < rows);
    }

    const auto focus = restored_focus ? restored_focus
                       : chrome       ? chrome->focused_action()
                                      : std::nullopt;
    append_settings_rows({left, y, width, step, visible}, state, focus, plan,
                         bool(projects.settings.encryption), label, button);

    label({left, y + h - 65 * step, width, 30 * step}, state.message);
    const float footer = y + h - 32 * step;
    button({left, footer, width * 0.18F, 26 * step}, "Save", "settings-save", "control",
           bool(projects.settings.save));
    button({left + width * 0.20F, footer, width * 0.42F, 26 * step}, "Package Project",
           "settings-export", "accent", bool(projects.settings.export_game));
    button({left + width * 0.80F, footer, width * 0.20F, 26 * step}, "Close", "settings-close");
}
} // namespace atlas::editor
