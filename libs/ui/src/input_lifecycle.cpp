/** @file @brief Safe cleanup and bounded serial callback delivery. */
#include "input_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::ui
{

/// @brief Missing or reused slots never resolve to another generation.
const detail::presentation_region* input_session::impl::region(element_handle target) const
{
    if (target.session != session || target.index >= slots.size())
    {
        return nullptr;
    }

    const auto index = slots[target.index];
    return index < regions.size() && regions[index].target == target ? &regions[index] : nullptr;
}

/// @brief Direct tree removal/hide/reparent is detected before subsequent route deliveries.
bool input_session::impl::eligible(element_handle target) const
{
    const auto ancestry_enabled = [&](element_handle current)
    {
        for (std::size_t depth = 0; current.generation != 0; ++depth)
        {
            const auto* value = region(current);
            if (!value || !value->visible || depth >= limits.max_route_depth ||
                !tree.contains(current) || !tree.requested(current).visible ||
                tree.parent(current) != value->parent)
            {
                return false;
            }

            const auto* binding = find(current);
            if (binding && (!binding->options.enabled || binding->retiring || binding->ended))
            {
                return false;
            }

            current = value->parent;
        }

        return true;
    };
    const auto bar = scrolling ? scrolling->geometry.find_scrollbar(target) : std::nullopt;
    return ancestry_enabled(target) && (!bar || (bar->enabled && ancestry_enabled(bar->viewport)));
}

/// @brief Cleanup keeps the old full identity even when the live tree has reused its slot.
event_response input_session::impl::send(element_handle current, event_kind kind, route_phase phase,
                                         element_handle target, input_event raw)
{
    if (stats.failed && !closing)
    {
        return {.stop = true, .rejected = true};
    }

    auto* binding = find(current);
    if (!binding)
    {
        return {};
    }

    if (stats.callbacks == limits.max_callbacks)
    {
        reject(frame_errc::capacity_exceeded);
        return {.stop = true, .rejected = true};
    }

    ++stats.callbacks;
    layout_point local = raw.position;
    layout_rect current_bounds{}, clip{}, target_bounds{};
    if (const auto* value = region(current))
    {
        current_bounds = value->bounds;
        clip = value->clip;
        const auto position = value->transform.try_local(value->border, raw.position);
        if (!position)
        {
            reject(frame_errc::arithmetic_overflow);
            return {.stop = true, .rejected = true};
        }

        local = *position;
    }

    if (const auto* value = region(target))
    {
        target_bounds = value->bounds;
    }

    diagnostics::operation_measurement scope{destinations, {"ui.input.callback", "ui.dispatch"}};
    auto response = binding->handler->on_event(
        {kind, phase, target, current, raw.position, local, target_bounds, current_bounds, clip,
         raw.key, stats.frame, delta, tree.contains(target), raw.action, raw.scroll},
        tree.commands());
    if (response.rejected)
    {
        scope.fail();
        reject(frame_errc::callback_failed);
        return {.stop = true, .rejected = true};
    }

    return response;
}

/// @brief State is invalidated before a cleanup callback can reject delivery.
void input_session::impl::clear_capture()
{
    dragging.reset();
    const auto previous = std::exchange(capture_target, {});
    if (previous.generation != 0)
    {
        (void)send(previous, event_kind::capture_lost, route_phase::direct, previous);
    }
}

/// @brief Hover transitions refer to geometric targets, not the capture recipient.
void input_session::impl::set_hover(element_handle target, input_event raw)
{
    if (hover_target == target)
    {
        return;
    }

    const auto previous = std::exchange(hover_target, {});
    if (previous.generation != 0)
    {
        (void)send(previous, event_kind::pointer_leave, route_phase::direct, previous, raw);
    }

    if (target.generation != 0 && eligible(target))
    {
        hover_target = target;
        (void)send(target, event_kind::pointer_enter, route_phase::direct, target, raw);
    }
}

/// @brief Reconciliation never invokes a removed target's raw input body.
void input_session::impl::reconcile()
{
    if (capture_target.generation != 0 && (!eligible(capture_target) || !scroll_capture_valid()))
    {
        clear_capture();
    }

    const auto* focus_binding = find(focus_target);
    if (focus_target.generation != 0 &&
        (!eligible(focus_target) || !focus_binding || !focus_binding->options.focusable))
    {
        set_focus({});
    }

    if (hover_target.generation != 0 && !eligible(hover_target))
    {
        set_hover({});
    }

    for (auto& binding : bindings)
    {
        if (binding.enabled && !eligible(binding.target))
        {
            binding.enabled = false;
            (void)send(binding.target, event_kind::disable, route_phase::direct, binding.target);
        }

        if (!binding.ended && (binding.retiring || !tree.contains(binding.target)))
        {
            binding.ended = true;
            if (binding.started)
            {
                (void)send(binding.target, event_kind::end, route_phase::direct, binding.target);
            }
        }
    }
}

/// @brief System order is stable registration identity order, independent of worker completion.
void input_session::impl::broadcast(event_kind kind)
{
    reconcile();
    for (auto& binding : bindings)
    {
        if (binding.enabled && eligible(binding.target))
        {
            (void)send(binding.target, kind, route_phase::direct, binding.target);
        }
    }

    reconcile();
}

/// @brief Earlier sealed publications survive; unsealed commands and stale input ownership do not.
void input_session::impl::reject(frame_errc code) noexcept
{
    if (stats.status)
    {
        stats.status = {code};
    }

    stats.failed = true;
}

/// @brief Finish cleanup exactly once after exiting the nested route.
frame_status input_session::impl::complete() noexcept
{
    if (stats.failed)
    {
        fail();
    }

    return stats.status;
}

/// @brief A failed frame loses unsealed writes and transient interaction state.
void input_session::impl::fail() noexcept
{
    activation_target = {};
    activation_key = 0;
    text_control = false;
    focus_shift = false;
    stats.failed = true;
    if (stats.status)
    {
        stats.status = {frame_errc::callback_failed};
    }

    stage = 5;
    focus_target = capture_target = hover_target = {};
    dragging.reset();
    scrolling.reset();
    if (!tree.commands().discard_pending())
    {
        diagnostics::write(destinations, diagnostics::log_level::warning, "ui.input",
                           "unsealed input command cleanup also failed");
    }

    diagnostics::write(destinations, diagnostics::log_level::warning, "ui.input",
                       "input frame failed; unsealed commands discarded");
}
} // namespace atlas::ui
