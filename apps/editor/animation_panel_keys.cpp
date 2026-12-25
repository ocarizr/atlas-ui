/** @file @brief Scalar keys, interpolation and event editing for the animation dock. */
#include "animation_panel.hpp"
#include "editor_text_field.hpp"
#include <algorithm>
#include <charconv>

namespace atlas::editor
{
namespace
{
using namespace ui_content;

/// @brief Parse the full field within the target number's range.
template <class T> std::optional<T> number(std::string_view input)
{
    T value{};
    const auto parsed = std::from_chars(input.data(), input.data() + input.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != input.data() + input.size())
    {
        return {};
    }

    return value;
}

/// @brief Resolve the source clip without retaining its iterator across edits.
auto find_clip(const document& source, std::string_view id)
{
    return std::ranges::find(source.animations, id, &authored_animation::id);
}

/// @brief Preserve declaration order at ties and assign canonical marker IDs.
void order_events(std::vector<animation_marker>& markers)
{
    std::stable_sort(markers.begin(), markers.end(),
                     [](const auto& a, const auto& b)
                     {
                         return a.time < b.time;
                     });
    std::uint32_t id = 0;
    for (auto& marker : markers)
    {
        marker.id = ++id;
    }
}

} // namespace

/// @brief Apply commands scoped to the current track, key or marker.
void animation_panel::execute_key_action(std::string_view action, document_session& session)
{
    auto& owner = state(session);
    auto& view = owner.views.at(owner.clip);
    const auto& source = session.document();
    const auto& clip = find_clip(source, owner.clip)->clip;
    const bool has_track = view.track < clip.tracks.size();
    const auto select_track = [&](std::size_t index)
    {
        view.track = index;
        view.page = index == clip.tracks.size() ? detail::event : detail::key;
        view.channel_element.clear();
        if (view.page == detail::key)
        {
            const auto& track = clip.tracks.at(index);
            view.channel_element = track.element;
            view.channel_property = track.property;
        }
    };
    if (action.starts_with("channel/"))
    {
        add_channel(action, session, view, clip.tracks.size());
    }
    else if (action.starts_with("track/"))
    {
        const auto track = number<std::size_t>(action.substr(6));
        if (!track || *track > clip.tracks.size())
        {
            error_ = "Invalid track";
            return;
        }

        select_track(*track);
        view.key = 0;
    }
    else if (action.starts_with("key/"))
    {
        const auto split = action.find('/', 4);
        if (split == action.npos)
        {
            error_ = "Invalid key";
            return;
        }

        const auto track = number<std::size_t>(action.substr(4, split - 4));
        const auto key = number<std::size_t>(action.substr(split + 1));
        if (!track || !key || *track > clip.tracks.size() ||
            *key >= (*track == clip.tracks.size() ? clip.markers.size()
                                                  : clip.tracks[*track].keys.size()))
        {
            error_ = "Invalid key";
            return;
        }

        select_track(*track);
        view.key = *key;
        view.time = view.page == detail::event ? clip.markers.at(view.key).time
                                               : clip.tracks.at(view.track).keys.at(view.key).time;
        view.playing = false;
        pose(session, owner, view);
    }
    else if (action == "previous-key" || action == "next-key" || action == "last-key")
    {
        const auto is_event = view.page == detail::event;
        if (!is_event && !has_track)
        {
            return;
        }

        const auto count = is_event ? clip.markers.size() : clip.tracks[view.track].keys.size();
        if (count)
        {
            const auto index = action == "last-key" ? count - 1
                               : action == "next-key"
                                   ? std::min(view.key + 1, count - 1)
                                   : view.key - std::min(view.key, std::size_t{1});
            const auto track = is_event ? clip.tracks.size() : view.track;
            execute("key/" + std::to_string(track) + "/" + std::to_string(index), session);
        }
    }
    else
    {
        edit_keys(action, session, view, clip);
    }
}

/// @brief Commit value and event key edits to authored history.
void animation_panel::edit_keys(std::string_view action, document_session& session, clip_view& view,
                                const animation_clip& clip)
{
    const auto& source = session.document();
    const bool has_track = view.track < clip.tracks.size();
    if (action == "add-key" && has_track)
    {
        const auto& track = clip.tracks[view.track];
        const auto value = session.animation_value(track.element, track.property);
        const auto next = std::ranges::lower_bound(track.keys, view.time, {}, &animation_key::time);
        view.key = static_cast<std::size_t>(next - track.keys.begin());
        edit(session,
             [&](auto& item)
             {
                 auto& keys = item.clip.tracks.at(view.track).keys;
                 const auto at = keys.begin() + static_cast<std::ptrdiff_t>(view.key);
                 if (at == keys.end() || at->time != view.time)
                 {
                     keys.insert(at, {view.time, value});
                 }
                 else
                 {
                     at->value = value;
                 }
             });
        view.page = detail::key;
    }
    else if (action == "delete-track" && has_track)
    {
        edit(session,
             [&](auto& item)
             {
                 item.clip.tracks.erase(item.clip.tracks.begin() +
                                        static_cast<std::ptrdiff_t>(view.track));
             });
        view.page = detail::timeline;
    }
    else if (action == "add-event")
    {
        view.track = clip.tracks.size();
        view.channel_element.clear();
        view.key = static_cast<std::size_t>(
            std::ranges::upper_bound(clip.markers, view.time, {}, &animation_marker::time) -
            clip.markers.begin());
        edit(session,
             [&](auto& item)
             {
                 item.clip.markers.push_back({view.time, 0, "event"});
                 order_events(item.clip.markers);
             });
        view.page = detail::event;
    }
    else if (action == "delete-event" && view.key < clip.markers.size())
    {
        edit(session,
             [&](auto& item)
             {
                 auto& markers = item.clip.markers;
                 markers.erase(markers.begin() + static_cast<std::ptrdiff_t>(view.key));
                 order_events(markers);
             });
        view.key = 0;
    }
    else if (action == "delete-key" && has_track && clip.tracks[view.track].keys.size() > 1)
    {
        edit(session,
             [&](auto& item)
             {
                 auto& keys = item.clip.tracks.at(view.track).keys;
                 keys.erase(keys.begin() + static_cast<std::ptrdiff_t>(view.key));
             });
        view.key = 0;
    }
    else if (action == "curve" && has_track)
    {
        edit(session,
             [&](auto& item)
             {
                 auto& curve = item.clip.tracks.at(view.track).keys.at(view.key).curve;
                 curve = static_cast<animation_curve>((static_cast<unsigned>(curve) + 1) % 5);
             });
    }
    else if (action == "event-kind" && view.key < clip.markers.size())
    {
        edit(session,
             [&](auto& item)
             {
                 auto& target = item.clip.markers.at(view.key).target;
                 target =
                     static_cast<animation_event_target>((static_cast<unsigned>(target) + 1) % 3);
                 if (target == animation_event_target::script && !source.script)
                 {
                     target = animation_event_target::audio;
                 }
             });
    }
}

/// @brief Open a text draft initialized from the authored value.
void animation_panel::edit_field(std::string_view field, document_session& session)
{
    auto& owner = state(session);
    auto& view = owner.views.at(owner.clip);
    const auto& selected = *find_clip(session.document(), owner.clip);
    std::string value;
    if (field == "name")
    {
        value = selected.name.empty() ? selected.id : selected.name;
    }
    else if (field == "duration")
    {
        value = std::to_string(selected.clip.duration.count());
    }
    else if (field == "trigger")
    {
        value = selected.trigger_model.empty()
                    ? std::string{}
                    : selected.trigger_model + "." + selected.trigger_action;
    }
    else if (view.page == detail::event)
    {
        const auto& marker = selected.clip.markers.at(view.key);
        value = field == "event-name" ? marker.name : std::to_string(marker.time.count());
    }
    else
    {
        const auto& key = selected.clip.tracks.at(view.track).keys.at(view.key);
        value = field == "value"       ? std::to_string(key.value)
                : field == "control-1" ? std::to_string(key.controls[0])
                : field == "control-2" ? std::to_string(key.controls[1])
                                       : std::to_string(key.time.count());
    }

    if (!admit_field(draft_.begin(value), error_))
    {
        return;
    }

    draft_.select_all();
    field_ = field;
    view.playing = false;
}

/// @brief Validate a draft before publishing one history revision.
bool animation_panel::commit_field(document_session& session)
{
    auto& owner = state(session);
    auto& view = owner.views.at(owner.clip);
    auto value = std::string{draft_.value()};
    auto selected_key = view.key;
    const auto scalar = number<float>(value);
    const auto time_value = number<animation_time::rep>(value);
    const auto separator = value.find('.');
    if (field_ == "trigger" && !value.empty() &&
        (separator == value.npos || separator == 0 || separator == value.size() - 1))
    {
        error_ = "Enter a ViewModel Action as model.action";
        return false;
    }

    if (field_ != "name" && field_ != "trigger" && field_ != "event-name")
    {
        const bool numeric = field_ == "value" || field_ == "control-1" || field_ == "control-2";
        if (numeric ? !scalar : !time_value)
        {
            error_ = "Enter a valid number";
            return false;
        }
    }

    if (!edit(session,
              [&](auto& item)
              {
                  if (field_ == "name")
                  {
                      item.name = value;
                  }
                  else if (field_ == "duration")
                  {
                      item.clip.duration = animation_time{*time_value};
                  }
                  else if (field_ == "trigger")
                  {

                      item.trigger_model = value.substr(0, separator);
                      item.trigger_action =
                          value.empty() ? std::string{} : value.substr(separator + 1);
                  }
                  else if (view.page == detail::event)
                  {
                      auto& event = item.clip.markers.at(view.key);
                      if (field_ == "event-name")
                      {
                          event.name = value;
                      }
                      else
                      {
                          const auto id = event.id;
                          event.time = animation_time{*time_value};
                          auto& markers = item.clip.markers;
                          std::ranges::stable_sort(markers, {}, &animation_marker::time);
                          selected_key = static_cast<std::size_t>(
                              std::ranges::find(markers, id, &animation_marker::id) -
                              markers.begin());
                          order_events(markers);
                      }
                  }
                  else
                  {
                      auto& keys = item.clip.tracks.at(view.track).keys;
                      if (field_ == "value")
                      {
                          keys.at(view.key).value = *scalar;
                      }
                      else if (field_ == "control-1" || field_ == "control-2")
                      {
                          keys.at(view.key).controls[field_ == "control-1" ? 0 : 1] = *scalar;
                      }
                      else
                      {
                          const auto time = animation_time{*time_value};
                          keys.at(view.key).time = time;
                          std::ranges::sort(keys, {}, &animation_key::time);
                          selected_key = static_cast<std::size_t>(
                              std::ranges::find(keys, time, &animation_key::time) - keys.begin());
                      }
                  }
              }))
    {
        return false;
    }

    view.key = selected_key;
    if (field_ == "time")
    {
        view.time = animation_time{*time_value};
    }

    return true;
}

/// @brief Insert a validated animation track before changing timeline selection.
void animation_panel::add_channel(std::string_view action, document_session& session,
                                  clip_view& view, std::size_t next_track)
{
    const auto index = number<unsigned>(action.substr(8));
    if (!index || *index > static_cast<unsigned>(ui::property::paint_alpha))
    {
        error_ = "Invalid channel";
        return;
    }

    const auto field = static_cast<ui::property>(*index);
    const std::string target{session.selected()};
    const auto value = session.animation_value(target, field);
    if (!edit(session,
              [&](auto& updated)
              {
                  updated.clip.tracks.push_back({target, field, {{view.time, value}}});
              }))
    {
        return;
    }

    view.track = next_track;
    view.channel_element = target;
    view.channel_property = field;
    view.scroll = view.track;
    view.key = 0;
    view.page = detail::timeline;
}
} // namespace atlas::editor
