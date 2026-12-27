/** @file @brief Deterministic bounded clock traversal and owner notification delivery. */
#include "instance_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <limits>

namespace atlas::ui_content
{
namespace
{

/// @brief Convert elapsed time without integer overflow; preserve fractional clock ticks.
animation_time scaled(animation_time elapsed, std::uint32_t rate, std::uint32_t& remainder)
{
    const auto whole = elapsed.count() / 100;
    const auto part = (elapsed.count() % 100) * rate + remainder;
    remainder = static_cast<std::uint32_t>(part % 100);
    const auto maximum = animation_time::max().count();
    if (whole > (maximum - part / 100) / rate)
    {
        return animation_time{-1};
    }

    return animation_time{whole * rate + part / 100};
}

/// @brief A half-open time interval in traversal order.
struct crossing
{
    animation_time from; ///< Excluded previous position.
    animation_time to;   ///< Included destination.
};

/// @brief Emit half-open crossings with stable declaration order for equal times.
template <class Emit>
bool cross(const std::vector<animation_marker>& markers, crossing interval, bool backwards,
           const Emit& emit)
{
    const auto [from, to] = interval;
    const auto lower = [&](animation_time position)
    {
        return std::ranges::lower_bound(markers, position, {}, &animation_marker::time);
    };
    const auto upper = [&](animation_time position)
    {
        return std::ranges::upper_bound(markers, position, {}, &animation_marker::time);
    };
    if (!backwards)
    {
        for (auto key = upper(from), end = upper(to); key != end; ++key)
        {
            if (!emit(*key))
            {
                return false;
            }
        }

        return true;
    }

    const auto begin = lower(to);
    for (auto end = lower(from); end != begin;)
    {
        const auto first = lower((end - 1)->time);
        for (auto key = first; key != end; ++key)
        {
            if (!emit(*key))
            {
                return false;
            }
        }

        end = first;
    }

    return true;
}
} // namespace

/// @brief A full queue reports failure before accepting another notification.
bool instance::impl::queue_event(animation_event event)
{
    if (animation_events.size() == detail::max_animation_events)
    {
        return false;
    }

    animation_events.push_back(std::move(event));
    return true;
}

/// @brief Retire old placement clocks before they can enqueue events for reused cells.
void instance::impl::retire_detached_animations()
{
    std::erase_if(players,
                  [&](const auto& player)
                  {
                      return player.entry && !generated->session.accepts(*player.entry);
                  });
}

/// @brief Advance one clock, bounding expensive traversal even for huge elapsed values.
bool instance::impl::advance_player(player& active, animation_time elapsed)
{
    auto& options = active.options;
    auto& clip = active.clip;
    if (active.retired || active.paused || elapsed == animation_time::zero())
    {
        return true;
    }

    if (reduced_motion)
    {
        if (options.traversals != 0)
        {
            const bool backwards =
                options.backwards !=
                (options.repeat == animation_repeat::ping_pong && options.traversals % 2 == 0);
            if (!queue_event({active.handle,
                              animation_event_kind::completed,
                              0,
                              {},
                              animation_event_target::cue,
                              active.entry}))
            {
                return false;
            }

            clip.position = backwards ? options.start : active.end;
            active.started = active.retired = clip.dirty = true;
        }

        return true;
    }

    if (!active.started)
    {
        const auto waiting = std::min(options.delay, elapsed);
        options.delay -= waiting;
        elapsed -= waiting;
        active.started = options.delay == animation_time::zero();
        clip.dirty |= active.started;
    }

    auto remaining = scaled(elapsed, options.rate_percent, active.remainder);
    if (remaining.count() < 0)
    {
        return false;
    }

    if (active.started && active.entry_markers)
    {
        if (!queue_entry_markers(active))
        {
            return false;
        }

        active.entry_markers = false;
    }

    const auto width = active.end - options.start;
    const auto initial_edge = options.backwards ? options.start : active.end;
    if (active.markers.empty() && remaining >= width && clip.position != initial_edge)
    {
        const auto full = remaining / width;
        const auto skipped =
            options.traversals == 0
                ? full
                : std::min(full, static_cast<animation_time::rep>(options.traversals - 1));
        remaining -= width * skipped;
        if (options.traversals != 0)
        {
            options.traversals -= static_cast<std::uint32_t>(skipped);
        }

        if (options.repeat == animation_repeat::ping_pong && skipped % 2 != 0)
        {
            options.backwards = !options.backwards;
            clip.position = options.start + (active.end - clip.position);
            clip.dirty = true;
        }
    }

    if (!advance_traversals(active, remaining))
    {
        return false;
    }

    return true;
}

/// @brief Emit authored markers at a fresh entry endpoint in declaration order.
bool instance::impl::queue_entry_markers(const player& active)
{
    const auto position = active.clip.position;
    auto marker = std::ranges::lower_bound(active.markers, position, {}, &animation_marker::time);
    while (marker != active.markers.end() && marker->time == position)
    {
        if (!marker->name.empty())
        {
            if (!queue_event({active.handle, animation_event_kind::marker, marker->id, marker->name,
                              marker->target, active.entry}))
            {
                return false;
            }
        }

        ++marker;
    }

    return true;
}

/// @brief Walk half-open playback intervals and handle their terminal edges.
bool instance::impl::advance_traversals(player& active, animation_time remaining)
{
    auto& options = active.options;
    auto& clip = active.clip;
    const auto emit = [&](const animation_marker& marker)
    {
        return queue_event({active.handle, animation_event_kind::marker, marker.id, marker.name,
                            marker.target, active.entry});
    };
    for (std::size_t crossings = 0; remaining > animation_time::zero(); ++crossings)
    {
        if (crossings == detail::max_animation_events)
        {
            return false;
        }

        const auto edge = options.backwards ? options.start : active.end;
        const auto distance = options.backwards ? clip.position - edge : edge - clip.position;
        const auto step = std::min(remaining, distance);
        const auto next = options.backwards ? clip.position - step : clip.position + step;
        if (!cross(active.markers, {clip.position, next}, options.backwards, emit))
        {
            return false;
        }

        clip.dirty = true;
        clip.position = next;
        remaining -= step;
        if (next != edge)
        {
            break;
        }

        if (options.traversals != 0)
        {
            --options.traversals;
            if (options.traversals == 0)
            {
                if (!queue_event({active.handle,
                                  animation_event_kind::completed,
                                  0,
                                  {},
                                  animation_event_target::cue,
                                  active.entry}))
                {
                    return false;
                }

                active.retired = true;
                break;
            }
        }

        if (options.repeat == animation_repeat::ping_pong)
        {
            options.backwards = !options.backwards;
        }
        else
        {
            clip.position = options.backwards ? active.end : options.start;
            if (!queue_entry_markers(active))
            {
                return false;
            }
        }
    }

    return true;
}

/// @brief Roll clocks and queue back together if event traversal exhausts its budget.
bool instance::impl::advance_players(animation_time elapsed)
{
    retire_detached_animations();

    /// @brief Preserve only clock state, never copy track or marker storage.
    struct clock_state
    {
        animation_options options; ///< Includes direction, delay and remaining trips.
        animation_time position;   ///< Previous local time.
        std::uint32_t remainder;   ///< Previous fractional time.
        bool dirty;                ///< Previous publication state.
        bool started;              ///< Previous delay status.
        bool retired;              ///< Previous terminal status.
        bool entry_markers;        ///< Whether the initial endpoint is still pending.
    };

    if (players.empty())
    {
        return true;
    }

    diagnostics::operation_measurement scope{diagnostics, {"ui.animation.advance", "ui.cpu"}};
    std::array<clock_state, detail::max_animation_players> previous{};
    const auto event_count = animation_events.size();
    std::size_t attempted = 0;
    for (auto& active : players)
    {
        previous.at(attempted++) = {active.options,      active.clip.position, active.remainder,
                                    active.clip.dirty,   active.started,       active.retired,
                                    active.entry_markers};
        if (advance_player(active, elapsed))
        {
            continue;
        }

        for (std::size_t index = 0; index < attempted; ++index)
        {
            auto& restored = players[index];
            const auto& old = previous[index];
            restored.options = old.options;
            restored.clip.position = old.position;
            restored.remainder = old.remainder;
            restored.clip.dirty = old.dirty;
            restored.started = old.started;
            restored.retired = old.retired;
            restored.entry_markers = old.entry_markers;
        }

        animation_events.resize(event_count);
        scope.fail();
        return false;
    }

    return true;
}
} // namespace atlas::ui_content
