/** @file @brief Best-effort terminal lifecycle, preserving the first cleanup failure. */
#include "input_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::ui
{
/// @brief Stop every retained handler even when a previous cleanup notification throws.
frame_status input_session::close_lifecycle(std::uint64_t frame, bool terminal)
{
    if (const auto status = impl_ ? impl_->check() : initialization_; !status)
    {
        return status;
    }

    if (impl_->terminal)
    {
        return {};
    }

    if (impl_->drag_frame || (!impl_->stats.closed && !impl_->stats.failed))
    {
        return {frame_errc::invalid_state};
    }

    if (!frame || frame <= impl_->stats.frame)
    {
        return {frame_errc::invalid_request};
    }

    const impl::guard guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations,
                                             {"ui.input.shutdown", "ui.dispatch"}};
    if (const auto status = impl_->tree.commands().begin_frame(frame); !status)
    {
        scope.fail();
        return status;
    }

    impl_->stats = {frame, 0, 0, false, false};
    const impl::guard closing{impl_->closing};
    impl_->terminal = terminal;
    impl_->stage = 0;
    impl_->text_control = false;
    impl_->focus_shift = false;
    impl_->clear_capture();
    impl_->set_focus({});
    impl_->set_hover({});
    for (auto& binding : impl_->bindings)
    {
        if (binding.enabled)
        {
            binding.enabled = false;
            (void)impl_->send(binding.target, event_kind::disable, route_phase::direct,
                              binding.target);
        }

        if (terminal && binding.started && !binding.ended)
        {
            binding.ended = true;
            (void)impl_->send(binding.target, event_kind::end, route_phase::direct, binding.target);
        }
    }

    if (terminal)
    {
        impl_->bindings.clear();
    }

    impl_->stats.closed = true;
    const auto status = impl_->complete();
    if (!status)
    {
        scope.fail();
    }

    return status;
}

/// @brief Release interaction and disable retained callbacks until the next begin-frame.
frame_status input_session::suspend(std::uint64_t frame)
{
    return close_lifecycle(frame, false);
}

/// @brief Finish the lifecycle and release every registration.
frame_status input_session::shutdown(std::uint64_t frame)
{
    return close_lifecycle(frame, true);
}
} // namespace atlas::ui
