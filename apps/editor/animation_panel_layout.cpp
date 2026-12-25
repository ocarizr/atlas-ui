/** @file @brief Clip list, scrollable tracks, ruler and inline key editors. */
#include "animation_panel.hpp"
#include <algorithm>
#include <atlas/ui/material.hpp>
#include <format>

namespace atlas::editor
{
namespace
{
using namespace ui_content;
/// @brief Logical row pitch shared by track hit-testing and rendering.
constexpr float row_height = 21.F;
/// @brief Separation between adjacent controls.
constexpr float gap = 3.F;
/// @brief Fallback interactive surface color.
constexpr std::array<float, 4> button_color{0.13F, 0.17F, 0.23F, 1.F};
/// @brief Timeline lane background.
constexpr std::array<float, 4> track_color{0.08F, 0.10F, 0.13F, 1.F};
/// @brief Track guides and scroll thumb.
constexpr std::array<float, 4> line_color{0.36F, 0.40F, 0.45F, 1.F};
/// @brief Accent for the current animation time.
constexpr std::array<float, 4> playhead_color{0.91F, 0.52F, 0.15F, 1.F};

/// @brief Add a timeline command with an accessible name.
void button(panel_plan& plan, ui::layout_rect bounds, std::string title, std::string action,
            bool selected = false)
{
    plan.controls.push_back({.bounds = bounds,
                             .color = button_color,
                             .label = std::move(title),
                             .action = {control_kind::animation, std::move(action)},
                             .color_key = selected ? "accent" : "control",
                             .selected = selected});
}

/// @brief Draw passive geometry without accepting input.
void line(panel_plan& plan, ui::layout_rect bounds, std::array<float, 4> color,
          std::string_view role)
{
    plan.controls.push_back({.bounds = bounds, .color = color, .label = {}, .color_key = role});
}

/// @brief Draw readable time divisions above the track keys.
void time_divisions(panel_plan& plan, ui::layout_rect ruler, animation_time duration)
{
    line(plan, ruler, track_color, "control");
    for (unsigned tick = 0; tick <= 10; ++tick)
    {
        const auto fraction = static_cast<float>(tick) / 10.F;
        const auto x = ruler.x + (ruler.width - 1.F) * fraction;
        const bool major = tick % 5 == 0;
        line(plan, {x, ruler.y + 17.F, 1.F, major ? 4.F : 2.F}, line_color, "muted_text");
        if (major && ruler.width >= 115.F)
        {
            constexpr float label_width = 37.F;
            const auto seconds = std::chrono::duration<double>(duration).count() * fraction;
            plan.controls.push_back({.bounds = {ruler.x + (ruler.width - label_width) * fraction,
                                                ruler.y, label_width, row_height},
                                     .color = {0, 0, 0, 0},
                                     .label = std::format("{:.3g}s", seconds),
                                     .role = accessibility::role::text});
        }
    }
}

/// @brief Dedicate room to clip creation while scroll buttons retain accessible names.
void clip_list_header(panel_plan& plan, ui::layout_rect list, float y)
{
    constexpr float step = 21.F;
    const auto x = list.x + list.width - 2.F * step;
    button(plan, {list.x, y, x - list.x - gap, row_height - gap}, "+ Clip", "new");
    button(plan, {x, y, step - gap, row_height - gap}, "Scroll clips up", "list-up");
    plan.controls.back().display_label = "^";
    button(plan, {x + step, y, step - gap, row_height - gap}, "Scroll clips down", "list-down");
    plan.controls.back().display_label = "v";
}

/// @brief Map a clip time to the normalized ruler coordinate.
float position(animation_time time, animation_time duration)
{
    return static_cast<float>(static_cast<double>(time.count()) /
                              static_cast<double>(duration.count()));
}

/// @brief Lay out equal-width commands in one row.
void toolbar(panel_plan& plan, ui::layout_rect area,
             std::initializer_list<std::pair<std::string, std::string>> actions)
{
    const auto width = area.width / static_cast<float>(actions.size());
    for (const auto& [caption, command] : actions)
    {
        button(plan, {area.x, area.y, width - gap, area.height}, caption, command);
        area.x += width;
    }
}

/// @brief Count complete rows within the clipped viewport.
std::size_t rows(float height)
{
    return static_cast<std::size_t>(std::max(0.F, height) / row_height);
}

/// @brief Identify paint, material and reflow channels before recording.
std::string name(ui::property property)
{
    const auto group =
        ui::material_slot(property) ? "Material / "
        : property <= ui::property::height || (property >= ui::property::margin_left &&
                                               property <= ui::property::canvas_y_anchor_max)
            ? "Layout / "
            : "Visual / ";
    return group + std::string{ui::property_name(property)};
}
} // namespace

/// @brief Resolve float names against the element's shader revision and UI ABI.
const animation_panel::material_reflection*
animation_panel::reflect_channels(document_session& session, std::string_view element)
{
    const auto target = session.preview_element(element);
    const auto material = target.generation ? session.preview().material(target) : std::nullopt;
    if (!material || !material->shader_source)
    {
        return nullptr;
    }

    const auto& source = material->shader_source;
    const auto cached =
        std::ranges::find_if(reflections_,
                             [&](const material_reflection& item)
                             {
                                 return item.kind == material->kind && item.source.lock() == source;
                             });
    if (cached != reflections_.end())
    {
        return &*cached;
    }

    std::erase_if(reflections_,
                  [](const material_reflection& item)
                  {
                      return item.source.expired();
                  });
    auto& reflection =
        reflections_.emplace_back(material_reflection{source, material->kind, {}, {}});
    auto reflected =
        ui_renderer::reflect_material_parameters({material->shader, material->kind, *source});
    if (auto* fields = reflected.value_if())
    {
        reflection.parameters = std::move(*fields);
    }
    else
    {
        reflection.error = "Unable to reflect shader parameters";
    }

    return &reflection;
}

/// @brief Label existing tracks using the shader on each animated element.
std::string animation_panel::track_label(const authored_animation& clip, std::size_t index,
                                         document_session& session)
{
    if (index == clip.clip.tracks.size())
    {
        return "Events";
    }

    const auto& track = clip.clip.tracks.at(index);
    auto label = ui::property_name(track.property);
    if (ui::material_slot(track.property))
    {
        if (const auto* reflection = reflect_channels(session, track.element))
        {
            const auto parameter = std::ranges::find(reflection->parameters, track.property,
                                                     &ui_renderer::material_parameter::slot);
            if (parameter != reflection->parameters.end())
            {
                label = parameter->name;
            }
        }
    }

    return track.element + " / " + std::string{label};
}

/// @brief Lay out clip ownership and the selected timeline editor.
void animation_panel::append(panel_plan& plan, ui::layout_rect dock, document_session& session)
{
    list_ = tracks_ = ruler_ = {};
    if (dock.width < 148.F || dock.height < 73.F)
    {
        return;
    }

    auto& owner = state(session);
    const auto& clips = session.document().animations;
    if (std::ranges::find(clips, owner.clip, &authored_animation::id) == clips.end())
    {
        owner.clip = clips.empty() ? std::string{} : clips.front().id;
    }

    button(plan, {dock.x + dock.width - 86.F, dock.y + 4.F, 80.F, row_height},
           owner.maximized ? "Restore" : "Maximize", "maximize");
    const auto y = dock.y + 29.F;
    const auto height = dock.height - 33.F;
    const auto left = std::clamp(dock.width * 0.24F, 99.F, 180.F);
    list_ = {dock.x + 4.F, y + row_height, left - 4.F, height - row_height};
    clip_list_header(plan, list_, y);
    const auto count = rows(list_.height);
    const auto maximum_offset = clips.size() > count ? clips.size() - count : 0;
    owner.clip_scroll = std::min(owner.clip_scroll, maximum_offset);
    for (std::size_t row = 0; row < count && row + owner.clip_scroll < clips.size(); ++row)
    {
        const auto& clip = clips[row + owner.clip_scroll];
        button(plan,
               {list_.x, list_.y + static_cast<float>(row) * row_height, list_.width,
                row_height - gap},
               clip.name.empty() ? clip.id : clip.name, "clip/" + clip.id, owner.clip == clip.id);
    }

    const ui::layout_rect main{dock.x + left + 5.F, y, dock.width - left - 9.F, height};
    if (owner.clip.empty() || main.width < 180.F)
    {
        return;
    }

    const auto& selected = *std::ranges::find(clips, owner.clip, &authored_animation::id);
    auto& view = owner.views[owner.clip];
    if (!view.channel_element.empty())
    {
        const auto channel =
            std::ranges::find_if(selected.clip.tracks,
                                 [&](const auto& track)
                                 {
                                     return track.element == view.channel_element &&
                                            track.property == view.channel_property;
                                 });
        view.track = static_cast<std::size_t>(channel - selected.clip.tracks.begin());
        if (channel == selected.clip.tracks.end() && view.page == detail::key)
        {
            view.page = detail::timeline;
        }
    }
    else if (view.page == detail::event)
    {
        view.track = selected.clip.tracks.size();
    }

    if (view.page == detail::timeline)
    {
        append_tracks(plan, main, selected, view, session);
    }
    else
    {
        append_details(plan, main, session, selected, view);
    }

    const auto& message = !error_.empty() ? error_
                          : view.page == detail::channels && !reflection_error_.empty()
                              ? reflection_error_
                              : view.last_event;
    if (!message.empty() && dock.width >= 460.F)
    {
        button(plan, {dock.x + left, dock.y + 4.F, dock.width - left - 90.F, row_height}, message,
               "clear-message");
    }
}

/// @brief Draw only the visible track window and collapse overlapping markers.
void animation_panel::append_tracks(panel_plan& plan, ui::layout_rect area,
                                    const authored_animation& clip, clip_view& view,
                                    document_session& session)
{
    toolbar(plan, {area.x, area.y, area.width, row_height - gap},
            {{view.playing ? "Pause" : "Play", "play"},
             {"Stop", "stop"},
             {"Tracks +", "channels"},
             {"Event +", "add-event"},
             {"Clip", "clip-settings"}});
    const auto left = std::clamp(area.width * 0.41F, 95.F, 214.F);
    const auto y = area.y + row_height;
    ruler_ = {area.x + left, y, area.width - left - 6.F, row_height};
    const auto timeline_width = ruler_.width;
    const auto step_width = 18.F;
    button(
        plan, {area.x, y, left - 2.F * step_width - gap, row_height - gap},
        std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(view.time).count()) +
            " ms",
        "begin");
    button(plan, {ruler_.x - 2.F * step_width, y, step_width - gap, row_height - gap},
           "Scroll tracks up", "up");
    plan.controls.back().display_label = "^";
    button(plan, {ruler_.x - step_width, y, step_width - gap, row_height - gap},
           "Scroll tracks down", "down");
    plan.controls.back().display_label = "v";
    time_divisions(plan, ruler_, clip.clip.duration);

    tracks_ = {area.x, y + row_height, area.width, area.height - 2.F * row_height};
    const auto count = rows(tracks_.height);
    const auto total = clip.clip.tracks.size() + 1;
    const auto max_scroll = total > count ? total - count : 0;
    view.scroll = std::min(view.scroll, max_scroll);
    line(plan, tracks_, track_color, "surface");
    for (std::size_t row = 0; row < count && row + view.scroll < total; ++row)
    {
        const auto index = row + view.scroll;
        const auto top = tracks_.y + static_cast<float>(row) * row_height;
        const bool events = index == clip.clip.tracks.size();
        const auto tag = track_label(clip, index, session);
        button(plan, {area.x, top, left - gap, row_height - gap}, tag,
               "track/" + std::to_string(index), view.track == index);
        line(plan, {ruler_.x, top + row_height / 2.F, timeline_width, 1.F}, line_color,
             "muted_text");
        const auto marker = [&](animation_time time, std::size_t key)
        {
            const auto x = ruler_.x + position(time, clip.clip.duration) * (timeline_width - 9.F);
            button(plan, {x, top + 5.F, 9.F, 10.F}, tag + " key " + std::to_string(key + 1),
                   "key/" + std::to_string(index) + "/" + std::to_string(key),
                   view.track == index && view.key == key);
            plan.controls.back().display_label = "";
            plan.controls.back().color_key =
                events || (view.track == index && view.key == key) ? "accent" : "muted_text";
        };
        const auto append_keys = [&](const auto& keys)
        {
            float previous = -10.F;
            for (std::size_t key = 0; key < keys.size(); ++key)
            {
                const auto x =
                    position(keys[key].time, clip.clip.duration) * (timeline_width - 9.F);
                if (x >= previous + 9.F)
                {
                    marker(keys[key].time, key);
                    previous = x;
                }
            }
        };
        if (events)
        {
            append_keys(clip.clip.markers);
        }
        else
        {
            append_keys(clip.clip.tracks[index].keys);
        }
    }

    const auto cursor = ruler_.x + position(view.time, clip.clip.duration) * (timeline_width - 1.F);
    line(plan, {cursor, y, 2.F, row_height + static_cast<float>(count) * row_height},
         playhead_color, "accent");
    if (max_scroll > 0 && tracks_.height >= row_height)
    {
        const auto thumb = tracks_.height * static_cast<float>(count) / static_cast<float>(total);
        const auto at = (tracks_.height - thumb) * static_cast<float>(view.scroll) /
                        static_cast<float>(max_scroll);
        line(plan, {area.x + area.width - 4.F, tracks_.y + at, 3.F, thumb}, line_color,
             "muted_text");
    }
}

/// @brief Compose the branch of the editor matching the current selection.
void animation_panel::append_details(panel_plan& plan, ui::layout_rect area,
                                     document_session& session, const authored_animation& clip,
                                     clip_view& view)
{
    const auto count = rows(area.height);
    auto row = [&](std::size_t index)
    {
        return ui::layout_rect{area.x, area.y + static_cast<float>(index) * row_height, area.width,
                               row_height - gap};
    };
    auto field = [&](std::string_view id, std::string label)
    {
        if (field_ == id)
        {
            label = editor_field_caption(draft_);
        }

        return std::pair{std::move(label), "field/" + std::string{id}};
    };
    toolbar(plan, row(0), {{"Timeline", "timeline"}, {"^", "up"}, {"v", "down"}});
    if (count < 2)
    {
        return;
    }

    if (view.page == detail::channels)
    {
        append_channel_picker(plan, area, session, clip, view);
        return;
    }

    if (view.page == detail::clip)
    {
        toolbar(plan, row(1),
                {field("name", "Rename"), {"Duplicate", "duplicate"}, {"Delete", "delete"}});
        if (count >= 3)
        {
            toolbar(plan, row(2),
                    {field("duration", "Duration (ns)"),
                     {"Reverse", "reverse"},
                     {view.bounce ? "Bounce on" : "Bounce off", "bounce"}});
        }

        if (count >= 4)
        {
            const auto trigger = clip.trigger_model.empty()
                                     ? "Model.Action"
                                     : clip.trigger_model + "." + clip.trigger_action;
            toolbar(plan, row(3),
                    {field("trigger", trigger),
                     {view.audition ? "Event monitor on" : "Event monitor off", "audition"}});
        }

        return;
    }

    append_key_details(plan, area, clip.clip, view);
}

/// @brief Filter eligible channels and display reflected names for the active shader.
void animation_panel::append_channel_picker(panel_plan& plan, ui::layout_rect area,
                                            document_session& session,
                                            const authored_animation& clip, clip_view& view)
{
    const auto count = rows(area.height);
    auto row = [&](std::size_t index)
    {
        return ui::layout_rect{area.x, area.y + static_cast<float>(index) * row_height, area.width,
                               row_height - gap};
    };
    tracks_ = area;
    const auto* reflection = reflect_channels(session, session.selected());
    reflection_error_ = reflection ? reflection->error : std::string{};
    const std::span<const ui_renderer::material_parameter> parameters =
        reflection ? std::span{reflection->parameters}
                   : std::span<const ui_renderer::material_parameter>{};
    const auto candidates = session.animation_channels(session.selected());
    const auto existing = [&](ui::property property)
    {
        return std::ranges::any_of(clip.clip.tracks,
                                   [&](const auto& track)
                                   {
                                       return track.element == session.selected() &&
                                              track.property == property;
                                   });
    };
    auto choices = candidates;
    const auto reflected = [&](ui::property property)
    {
        return std::ranges::find(parameters, property, &ui_renderer::material_parameter::slot);
    };
    std::erase_if(choices,
                  [&](ui::property property)
                  {
                      return existing(property) ||
                             (reflection && property > ui::property::material_alpha &&
                              ui::material_slot(property) &&
                              reflected(property) == parameters.end());
                  });
    view.channel =
        std::min(view.channel, choices.size() > count - 1 ? choices.size() - count + 1 : 0);
    for (std::size_t index = 0; index < count - 1 && index + view.channel < choices.size(); ++index)
    {
        const auto property = choices[index + view.channel];
        const auto parameter = reflected(property);
        const auto label =
            parameter == parameters.end() ? name(property) : "Shader / " + parameter->name;
        button(plan, row(index + 1), std::string{session.selected()} + " / " + label,
               "channel/" + std::to_string(static_cast<unsigned>(property)));
    }
}

/// @brief Compose the selected scalar key or event without changing transcription state.
void animation_panel::append_key_details(panel_plan& plan, ui::layout_rect area,
                                         const animation_clip& clip, clip_view& view)
{
    const auto count = rows(area.height);
    auto row = [&](std::size_t index)
    {
        return ui::layout_rect{area.x, area.y + static_cast<float>(index) * row_height, area.width,
                               row_height - gap};
    };
    auto field = [&](std::string_view id, std::string label)
    {
        if (field_ == id)
        {
            label = editor_field_caption(draft_);
        }

        return std::pair{std::move(label), "field/" + std::string{id}};
    };
    const bool is_event = view.page == detail::event;
    if (!is_event && view.track >= clip.tracks.size())
    {
        return;
    }

    const auto total = is_event ? clip.markers.size() : clip.tracks[view.track].keys.size();
    view.key = total ? std::min(view.key, total - 1) : 0;
    constexpr std::array curves{"Step", "Linear", "Smoothstep", "Cubic", "Spring"};
    constexpr std::array targets{"Cue", "Script", "Audio cue"};
    if (is_event)
    {
        if (total)
        {
            const auto& marker = clip.markers[view.key];
            toolbar(plan, row(1),
                    {field("event-name", marker.name),
                     {targets[static_cast<unsigned>(marker.target)], "event-kind"},
                     field("time", "Time (ns)")});
        }
        else
        {
            button(plan, row(1), "Add event at playhead", "add-event");
        }
    }
    else
    {
        const auto& key = clip.tracks[view.track].keys[view.key];
        toolbar(plan, row(1),
                {field("value", "Value " + std::to_string(key.value)),
                 {curves[static_cast<unsigned>(key.curve)], "curve"},
                 field("time", "Time (ns)")});
    }

    if (count >= 3 && total)
    {
        toolbar(
            plan, row(2),
            {{is_event ? "Add event" : "Record key", is_event ? "add-event" : "add-key"},
             {"Delete key", is_event ? "delete-event" : "delete-key"},
             {is_event ? "Last event" : "Delete track", is_event ? "last-key" : "delete-track"}});
    }

    if (count >= 4 && total > 1)
    {
        toolbar(plan, row(3),
                {{"Previous key", "previous-key"},
                 {std::to_string(view.key + 1) + " / " + std::to_string(total), "last-key"},
                 {"Next key", "next-key"}});
    }

    if (!is_event && count >= 5)
    {
        const auto& key = clip.tracks[view.track].keys[view.key];
        if (key.curve == animation_curve::cubic)
        {
            toolbar(plan, row(4),
                    {field("control-1", "Cubic 1 " + std::to_string(key.controls[0])),
                     field("control-2", "Cubic 2 " + std::to_string(key.controls[1]))});
        }
    }
}
} // namespace atlas::editor
