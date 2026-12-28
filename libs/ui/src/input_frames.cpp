/** @file @brief Increasing input frames and ordered serial event/work boundaries. */
#include "drag_metadata.hpp"
#include "input_state.hpp"
#include <atlas/diagnostics/services.hpp>
#include <cmath>

namespace atlas::ui
{
/// @brief All potentially throwing geometry preparation precedes command-frame admission.
frame_status input_session::begin_frame(std::uint64_t frame, const element_snapshot& source,
                                        const layout_snapshot& geometry, float delta_seconds)
{
    if (const auto status = impl_ ? impl_->check() : initialization_; !status)
    {
        return status;
    }

    if (impl_->drag_frame || impl_->terminal || (!impl_->stats.closed && !impl_->stats.failed))
    {
        return {frame_errc::invalid_state};
    }

    if (!frame || frame <= impl_->stats.frame || source.session() != impl_->session ||
        !std::isfinite(delta_seconds) || delta_seconds < 0)
    {
        return {frame_errc::invalid_request};
    }

    if (source.elements().size() > impl_->limits.max_nodes)
    {
        return {frame_errc::capacity_exceeded};
    }

    const impl::guard guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations, {"ui.input.prepare", "ui.cpu"}};
    std::pmr::vector<detail::presentation_region> prepared(0, impl_->memory.get());
    detail::paint_preparation unused{impl_->memory.get()};
    if (const auto status = detail::prepare_paint(source, geometry, impl_->memory.get(), {}, unused,
                                                  &prepared, false);
        !status)
    {
        scope.fail();
        return status;
    }

    std::size_t count = 0;
    for (const auto& value : prepared)
    {
        count = std::max(count, std::size_t{value.target.index} + 1);
    }

    std::pmr::vector<std::size_t> slots(count, prepared.size(), impl_->memory.get());
    std::pmr::vector<std::size_t> depths(count, 0, impl_->memory.get());
    for (std::size_t i = 0; i < prepared.size(); ++i)
    {
        const auto& value = prepared[i];
        slots[value.target.index] = i;
        const auto depth = value.parent.generation != 0 ? depths[value.parent.index] + 1 : 1;
        depths[value.target.index] = depth;
        const auto* binding = impl_->find(value.target);
        if (binding && !binding->retiring && !binding->ended &&
            depth > impl_->limits.max_route_depth)
        {
            scope.fail();
            return {frame_errc::capacity_exceeded};
        }
    }

    std::unique_ptr<scroll_input_frame> scrolls;
    if (!geometry.scrolls().empty() || !geometry.scrollbars().empty())
    {
        scrolls = std::make_unique<scroll_input_frame>(source, geometry, impl_->memory.get());
    }

    if (const auto status = impl_->tree.commands().begin_frame(frame); !status)
    {
        scope.fail();
        return status;
    }

    auto previous_scrolls = std::move(impl_->scrolling);
    impl_->scrolling = std::move(scrolls);
    impl_->regions.swap(prepared);
    impl_->slots.swap(slots);
    impl_->stats = {frame, 0, 0, false, false};
    impl_->delta = delta_seconds;
    impl_->stage = 1;
    {
        impl_->reconcile();
        if (previous_scrolls)
        {
            impl_->preserve_scroll_anchor(*previous_scrolls);
        }

        std::erase_if(impl_->bindings,
                      [](const auto& value)
                      {
                          return value.ended;
                      });
        detail::prune_drag_metadata(*impl_);
        impl_->start_bindings();
        impl_->reconcile();
    }

    const auto result = impl_->complete();
    if (!result)
    {
        scope.fail();
    }

    return result;
}

/// @brief Lifecycle starts only after all new-frame allocations and scroll preparation succeed.
void input_session::impl::start_bindings()
{
    for (const auto& value : regions)
    {
        auto* binding = find(value.target);
        if (!binding || !eligible(value.target))
        {
            continue;
        }

        if (!binding->started)
        {
            binding->started = true;
            (void)send(value.target, event_kind::start, route_phase::direct, value.target);
        }

        if (!binding->enabled && eligible(value.target))
        {
            binding->enabled = true;
            (void)send(value.target, event_kind::enable, route_phase::direct, value.target);
        }
    }
}

/// @brief Whole-batch preflight rejects invalid replay before process-input or raw callbacks.
frame_status input_session::process(std::span<const input_event> events)
{
    return process_packets(events, false);
}

/// @brief Cross-view routing preserves packet order without broadcasting process-input twice.
frame_status input_session::process_more(std::span<const input_event> events)
{
    return process_packets(events, true);
}

/// @brief Preflight each admitted chunk before callbacks and charge the cumulative frame budget.
frame_status input_session::process_packets(std::span<const input_event> events, bool append)
{
    if (const auto status = impl_ ? impl_->open() : initialization_; !status)
    {
        return status;
    }

    if (impl_->stage != (append ? 2U : 1U))
    {
        return {frame_errc::invalid_state};
    }

    if (events.size() > impl_->limits.max_events - impl_->stats.events)
    {
        return {frame_errc::capacity_exceeded};
    }

    if (const auto status = validate_input_events(events); !status)
    {
        return status;
    }

    const impl::guard guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations,
                                             {"ui.input.process", "ui.dispatch"}};
    {
        impl_->stage = 2;
        if (!append)
        {
            impl_->broadcast(event_kind::process_input);
        }

        for (const auto& value : events)
        {
            if (impl_->stats.failed)
            {
                break;
            }

            ++impl_->stats.events;
            impl_->process_one(value);
        }
    }

    const auto result = impl_->complete();
    if (!result)
    {
        scope.fail();
    }

    return result;
}

/// @brief Shared shape validation prevents a malformed suffix from admitting a navigation prefix.
frame_status validate_input_events(std::span<const input_event> events)
{
    for (const auto& value : events)
    {
        if ((value.kind == input_kind::text_input &&
             (value.key < 32 || (value.key >= 127 && value.key <= 159) || value.key > 0x10ffff ||
              (value.key >= 0xd800 && value.key <= 0xdfff))) ||
            value.kind > input_kind::pointer_scroll || !std::isfinite(value.position.x) ||
            !std::isfinite(value.position.y) || !std::isfinite(value.scroll.x) ||
            !std::isfinite(value.scroll.y) ||
            (value.kind != input_kind::pointer_scroll && value.scroll != layout_point{}) ||
            (value.kind == input_kind::action) != value.action.has_value() ||
            (value.action &&
             (!value.action->action || !value.action->frame ||
              value.action->type > input::value_type::axis2d ||
              value.action->phase > input::action_phase::cancelled ||
              !std::isfinite(value.action->value.x) || !std::isfinite(value.action->value.y))))
        {
            return {frame_errc::invalid_request};
        }
    }

    return {};
}

/// @brief Caller-owned job phases may run and join between these serial dispatch methods.
frame_status input_session::impl::system_stage(event_kind kind)
{
    if (const auto status = open(); !status)
    {
        return status;
    }

    const unsigned expected = kind == event_kind::tick        ? 2U
                              : kind == event_kind::late_tick ? 3U
                                                              : 4U;
    const unsigned next = expected == 4 ? 0U : expected + 1;
    if (drag_frame)
    {
        return {frame_errc::invalid_state};
    }

    if (stage != expected)
    {
        return {frame_errc::invalid_state};
    }

    const guard lock{busy};
    diagnostics::operation_measurement scope{destinations, {"ui.input.system", "ui.dispatch"}};
    {
        stage = next;
        broadcast(kind);
        if (stats.failed)
        {
            const auto result = complete();
            if (!result)
            {
                scope.fail();
            }

            return result;
        }

        if (!next)
        {
            flush_scroll();
            if (stats.failed)
            {
                const auto result = complete();
                if (!result)
                {
                    scope.fail();
                }

                return result;
            }

            stats.closed = true;
        }
    }

    const auto result = complete();
    if (!result)
    {
        scope.fail();
    }

    return result;
}

/// @brief Tick cannot precede input processing, including an empty input batch.
frame_status input_session::tick()
{
    if (!impl_)
    {
        return initialization_;
    }

    return impl_->system_stage(event_kind::tick);
}

/// @brief Late-tick follows tick and the caller's chosen synchronization point.
frame_status input_session::late_tick()
{
    if (!impl_)
    {
        return initialization_;
    }

    return impl_->system_stage(event_kind::late_tick);
}

/// @brief End-frame production does not implicitly seal or apply consumer commands.
frame_status input_session::end_frame()
{
    if (!impl_)
    {
        return initialization_;
    }

    return impl_->system_stage(event_kind::end_frame);
}

} // namespace atlas::ui
