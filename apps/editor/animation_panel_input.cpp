/** @file @brief Timeline scrubbing, scroll and inline edit input. */
#include "animation_panel.hpp"
#include <algorithm>
#include <cmath>

namespace atlas::editor
{
namespace
{
using namespace ui_content;

/// @brief Resolve the clip under the active ruler.
auto find_clip(const document& source, std::string_view id)
{
    return std::ranges::find(source.animations, id, &authored_animation::id);
}

/// @brief Hit-test logical dock geometry.
bool contains(ui::layout_rect rect, ui::layout_point point)
{
    return point.x >= rect.x && point.x < rect.x + rect.width && point.y >= rect.y &&
           point.y < rect.y + rect.height;
}
} // namespace

/// @brief Convert the ruler coordinate to a silent, snapped seek.
void animation_panel::seek_pointer(document_session& session, float x)
{
    auto& owner = state(session);
    const auto selected = find_clip(session.document(), owner.clip);
    if (selected == session.document().animations.end())
    {
        return;
    }

    auto& view = owner.views.at(owner.clip);
    const auto fraction = std::clamp((x - ruler_.x) / ruler_.width, 0.F, 1.F);
    const double snapped = std::round(static_cast<double>(fraction) * 100.0) / 100.0;
    view.time = snapped == 1.0
                    ? selected->clip.duration
                    : animation_time{static_cast<animation_time::rep>(
                          snapped * static_cast<double>(selected->clip.duration.count()))};
    view.playing = false;
    pose(session, owner, view);
}

/// @brief Scroll the owning list or capture a ruler gesture until release.
bool animation_panel::route_pointer(const input::event& event, ui::layout_point point,
                                    document_session& session, bool has_clip)
{
    const auto wheel = event.value.y;
    const bool over_list = contains(list_, point);
    if (event.kind == input::event_kind::pointer_scroll && std::isfinite(wheel) && wheel != 0 &&
        (over_list || (has_clip && contains(tracks_, point))))
    {
        auto& owner = state(session);
        auto& view = owner.views[owner.clip];
        auto& offset = over_list                       ? owner.clip_scroll
                       : view.page == detail::channels ? view.channel
                                                       : view.scroll;
        const auto steps = static_cast<std::size_t>(std::clamp(std::abs(wheel), 1.F, 32.F));
        offset = wheel > 0 ? offset + steps : offset - std::min(offset, steps);
        return true;
    }

    const bool primary = event.device.kind == input::device_kind::pointer &&
                         event.kind == input::event_kind::control_changed &&
                         event.control == input::pointer_control::primary;
    if (primary && event.value.x > 0 && contains(ruler_, point) && has_clip)
    {
        scrubbing_ = event.device;
    }

    if (scrubbing_ == event.device && (primary || event.kind == input::event_kind::pointer_motion))
    {
        seek_pointer(session, point.x);
        if (primary && event.value.x == 0)
        {
            scrubbing_.reset();
        }

        return true;
    }

    return false;
}

/// @brief Route pointer capture, wheel scrolling and field edits before the Designer.
bool animation_panel::input(std::span<const input::event> events,
                            std::vector<input::event>& forwarded, document_session& session,
                            float density, const editor_clipboard& clipboard)
{
    auto& owner = state(session);
    bool changed = false;
    for (const auto& event : events)
    {
        const ui::layout_point point{event.position.x / density, event.position.y / density};
        const bool keyboard = event.device.kind == input::device_kind::keyboard &&
                              event.kind == input::event_kind::control_changed;
        const auto key = static_cast<input::key>(event.control);
        if (event.kind == input::event_kind::focus_lost ||
            event.kind == input::event_kind::source_reset ||
            event.kind == input::event_kind::pointer_cancel)
        {
            scrubbing_.reset();
            control_ = shift_ = false;
        }
        else if (keyboard && key == input::key::control)
        {
            control_ = event.value.x > 0;
        }
        else if (keyboard && key == input::key::shift)
        {
            shift_ = event.value.x > 0;
        }

        try
        {
            if (route_pointer(event, point, session, !owner.clip.empty()))
            {
                changed = true;
                continue;
            }

            if (!field_.empty() && event.kind == input::event_kind::text_input)
            {
                changed |= draft_.append(static_cast<char32_t>(event.control));
                continue;
            }

            if (!field_.empty() && keyboard)
            {
                if (event.value.x > 0 && key == input::key::enter)
                {
                    commit_field(session);
                    field_.clear();
                    error_.clear();
                }
                else if (event.value.x > 0 && key == input::key::escape)
                {
                    field_.clear();
                    error_.clear();
                }
                else if (event.value.x > 0)
                {
                    (void)edit_field_key(draft_, key, control_, shift_, clipboard, error_);
                }

                changed = true;
                continue;
            }
        }
        catch (const std::logic_error& e)
        {
            error_ = e.what();
            changed = true;
            continue;
        }

        forwarded.push_back(event);
    }

    return changed;
}
} // namespace atlas::editor
