/** @file @brief Monotonic, bounded owner dispatch with deferred mapping activation. */
#include "input_state.hpp"
#include <cmath>

namespace atlas::input
{
/// @brief All metadata validation precedes the first callback or control-state publication.
input_status input_system::dispatch(std::uint64_t frame, double time_seconds,
                                    std::span<const event> events, input_listener& listener)
{
    if (const auto error = impl_ ? impl_->check() : status_; error != input_status::ok)
    {
        return error;
    }

    if (impl_->stats.failed)
    {
        return input_status::reset_required;
    }

    if (!frame || frame <= impl_->stats.frame || !std::isfinite(time_seconds) ||
        time_seconds < impl_->time)
    {
        return input_status::invalid_frame;
    }

    if (events.size() > impl_->limits.max_events ||
        impl_->epoch >
            std::numeric_limits<std::uint64_t>::max() - events.size() - impl_->contexts.size() - 1)
    {
        return input_status::event_capacity;
    }

    const impl::guard guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations, {"input.dispatch", "input.cpu"}};
    if (const auto error = impl_->preflight(events); error != input_status::ok)
    {
        scope.fail();
        return error;
    }

    impl_->stats = {.frame = frame};
    impl_->time = time_seconds;
    impl_->listener = &listener;
    const auto result = impl_->deliver(events);
    impl_->listener = nullptr;
    if (result != input_status::ok)
    {
        scope.fail();
        return impl_->fail(result);
    }

    return input_status::ok;
}

/// @brief Only already validated packets reach this stage. Every failure requires recovery.
input_status input_system::impl::deliver(std::span<const event> events)
{
    bool changed = false;
    for (const auto request : pending)
    {
        auto* map = context(request.context);
        if (!map)
        {
            return input_status::unknown_context;
        }

        if (map->enabled != request.enabled)
        {
            map->enabled = request.enabled;
            map->rearm = true;
        }
    }

    pending.clear();
    for (auto& context : contexts)
    {
        if (!context.rearm)
        {
            continue;
        }

        context.rearm = false;
        changed = true;
        if (context.enabled)
        {
            context.activated = ++epoch;
        }
    }

    if (changed)
    {
        if (const auto error = recompute(true); error != input_status::ok)
        {
            return error;
        }
    }

    for (const auto& value : events)
    {
        ++stats.events;
        if (const auto error = raw(value); error != input_status::ok)
        {
            return error;
        }

        if (const auto error = apply(value); error != input_status::ok)
        {
            return error;
        }

        const bool cancel = value.kind == event_kind::focus_lost ||
                            value.kind == event_kind::source_reset ||
                            value.kind == event_kind::device_disconnected ||
                            value.kind == event_kind::pointer_cancel;
        if (const auto error = recompute(cancel); error != input_status::ok)
        {
            return error;
        }
    }

    return recompute(false);
}
} // namespace atlas::input
