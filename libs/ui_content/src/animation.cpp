/** @file @brief Owner-driven animation clock, curve evaluation and command publication. */
#include "animation_document.hpp"
#include "animation_values.hpp"
#include "instance_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <cmath>
#include <set>
#include <utility>

namespace atlas::ui_content
{
/// @brief Hold outside the keyed interval and evaluate the outgoing rule within a segment.
float detail::sample(const std::vector<animation_key>& keys, animation_time position)
{
    const auto next = std::ranges::upper_bound(keys, position, {}, &animation_key::time);
    if (next == keys.begin())
    {
        return next->value;
    }

    const auto& left = *(next - 1);
    if (next == keys.end() || left.curve == animation_curve::step)
    {
        return left.value;
    }

    const auto fraction = static_cast<double>((position - left.time).count()) /
                          static_cast<double>((next->time - left.time).count());

    return static_cast<float>(std::lerp(static_cast<double>(left.value),
                                        static_cast<double>(next->value),
                                        ease(left.curve, left.controls, fraction)));
}

/// @brief Resolve a candidate without modifying existing players.
instance::impl::playback instance::impl::resolve(const instance& view, animation_clip& clip,
                                                 animation_repeat repeat,
                                                 const std::optional<entry_ticket>& entry)
{
    if (clip.duration <= animation_time::zero() || (clip.tracks.empty() && clip.markers.empty()) ||
        clip.tracks.size() > detail::max_animation_tracks || repeat > animation_repeat::loop)
    {
        return {};
    }

    impl::playback candidate{clip.duration, repeat, {}};
    candidate.tracks.reserve(clip.tracks.size());
    std::set<std::pair<std::uint32_t, ui::property>> targets;
    for (auto& track : clip.tracks)
    {
        const auto target = entry ? view.find(*entry, track.element) : view.find(track.element);
        const auto key = std::pair{target.index, track.property};
        if (state_channels.contains(key))
        {
            return {};
        }

        if (!entry && properties.contains(key))
        {
            diagnostics::write(diagnostics, diagnostics::log_level::warning, "ui.animation",
                               "Animation track targets a property owned by an MVVM binding");
            return {};
        }

        if (!tree.contains(target) || !detail::validate_animation_track(track, clip.duration))
        {
            return {};
        }

        if (ui::paint_color_slot(track.property))
        {
            const auto paint = tree.paint(target);
            if (!paint.fill && !paint.image && !paint.material)
            {
                return {};
            }
        }

        if (track.property == ui::property::spacing)
        {
            const auto panel = tree.panel(target);
            if (!std::holds_alternative<ui::horizontal_layout>(panel) &&
                !std::holds_alternative<ui::vertical_layout>(panel))
            {
                return {};
            }
        }

        if (track.property >= ui::property::canvas_x_offset_min &&
            track.property <= ui::property::canvas_y_anchor_max && !tree.canvas_slot_for(target))
        {
            return {};
        }

        if (ui::material_slot(track.property))
        {
            const auto material = tree.material(target);
            if (!material ||
                !ui::valid_material_slot(material->kind, track.property, track.keys.front().value))
            {
                return {};
            }
        }

        if (!targets.insert(key).second)
        {
            return {};
        }

        candidate.tracks.push_back({target, track.property, std::move(track.keys)});
    }

    return candidate;
}

/// @brief Preserve the original single-player API for existing hosts.
bool instance::play_animation(animation_clip clip, animation_repeat repeat)
{
    (void)impl_->tree.size();
    if (clip.tracks.empty())
    {
        return {};
    }

    if (!impl_->players.empty() || !impl_->animation_states.empty())
    {
        return {};
    }

    auto candidate = impl_->resolve(*this, clip, repeat);
    if (candidate.duration.count() <= 0)
    {
        return false;
    }

    impl_->animation = std::move(candidate);
    return true;
}

/// @brief Cancel timing and any undelivered completion while holding already applied values.
void instance::stop_animation()
{
    (void)impl_->tree.size();
    impl_->animation.reset();
}

/// @brief Normalize in integer time and avoid overflow even for the largest elapsed value.
bool instance::advance_animation(animation_time elapsed)
{
    (void)impl_->tree.size();
    if (elapsed < animation_time::zero())
    {
        return {};
    }

    if (!impl_->advance_players(elapsed))
    {
        return false;
    }

    impl_->advance_states(elapsed);
    auto& active = impl_->animation;
    if (!active || elapsed == animation_time::zero())
    {
        return true;
    }

    const auto remaining = active->duration - active->position;
    auto next = active->position;
    if (active->repeat == animation_repeat::loop)
    {
        const auto offset = elapsed % active->duration;
        next = offset >= remaining ? offset - remaining : active->position + offset;
    }
    else if (remaining > animation_time::zero())
    {
        next += std::min(remaining, elapsed);
        active->completed |= next == active->duration;
    }

    active->dirty |= next != active->position;
    active->position = next;
    return true;
}

/// @brief Explicit seeking selects a pose and clears previous completion without firing events.
bool instance::seek_animation(animation_time position)
{
    (void)impl_->tree.size();
    if (position < animation_time::zero())
    {
        return {};
    }

    if (auto& active = impl_->animation)
    {
        active->position = active->repeat == animation_repeat::loop
                               ? position % active->duration
                               : std::min(position, active->duration);
        active->dirty = true;
        active->completed = false;
    }

    return true;
}

/// @brief Distinguish a stopped player from an active clip at time zero.
std::optional<animation_time> instance::animation_position() const
{
    (void)impl_->tree.size();
    if (const auto& active = impl_->animation)
    {
        return active->position;
    }

    return std::nullopt;
}

/// @brief Return the natural end transition once to the owner.
bool instance::take_animation_completion()
{
    (void)impl_->tree.size();
    if (auto& active = impl_->animation)
    {
        return std::exchange(active->completed, false);
    }

    return false;
}

/// @brief Admit the entire live sample in deterministic track order after a capacity preflight.
bool instance::publish_animation()
{
    (void)impl_->tree.size();
    if (!impl_->publish_players())
    {
        return false;
    }

    auto& active = impl_->animation;
    if (!active || !active->dirty)
    {
        return true;
    }

    diagnostics::operation_measurement scope{impl_->diagnostics, {"ui.animation.sample", "ui.cpu"}};
    const auto live = [&](const impl::resolved_track& track)
    {
        return impl_->tree.contains(track.target);
    };
    const auto writes = std::ranges::count_if(active->tracks, live);
    auto& commands = impl_->tree.commands();
    if (writes > 0)
    {
        if (!commands.require_capacity(static_cast<std::size_t>(writes)))
        {
            scope.fail();
            return false;
        }

        for (const auto& track : active->tracks)
        {
            if (live(track))
            {
                if (!commands.set(track.target, track.property,
                                  detail::sample(track.keys, active->position),
                                  detail::animation_producer))
                {
                    scope.fail();
                    return false;
                }
            }
        }
    }

    active->dirty = false;
    return true;
}
} // namespace atlas::ui_content
