/** @file @brief Window-scoped admission, weak leases and explicit transfer confirmation. */
#include "drag_state.hpp"
#include "preparation_limit.hpp"
#include <limits>

namespace atlas::ui
{
/// @brief Validate independent work budgets and reserve bounded view leases.
drag_drop_session::impl::impl(drag_limits policy,
                              std::shared_ptr<std::pmr::memory_resource> resource,
                              diagnostics::services services)
    : limits(policy), memory(std::move(resource)), sinks(std::move(services)),
      views(0, memory.get())
{
    views.reserve(limits.max_views);
}

/// @brief Check thread affinity and non-reentrant frame admission before mutable access.
frame_status drag_drop_session::impl::check(bool require_open) const noexcept
{
    if (!jobs::is_coordinator_thread() || owner != std::this_thread::get_id() || busy ||
        (require_open && !open))
    {
        return {owner == std::this_thread::get_id() ? frame_errc::invalid_state
                                                    : frame_errc::wrong_thread};
    }

    return {};
}

/// @brief Own one window interaction domain without a private pool or native dependencies.
drag_drop_session::drag_drop_session(drag_limits limits,
                                     std::shared_ptr<std::pmr::memory_resource> memory,
                                     diagnostics::services sinks)
{
    if (!jobs::is_coordinator_thread() || !limits.max_views || limits.max_views > 1024 ||
        !limits.max_queries || limits.max_queries > 16777216)
    {
        initialization_ = {frame_errc::invalid_request};
        return;
    }

    if (!memory)
    {
        memory = {std::pmr::new_delete_resource(), [](auto*)
                  {
                  }};
    }

    if (!detail::preparation_limit::admit(memory.get()))
    {
        initialization_ = {frame_errc::storage_exhausted};
        return;
    }

    impl_ = std::make_unique<impl>(limits, std::move(memory), std::move(sinks));
}

/// @brief Own one window interaction domain without a private pool or native dependencies.
drag_drop_session::~drag_drop_session()
{
    if (!impl_ || !impl_->check(false))
    {
        return;
    }

    if (auto lease = impl_->source.lifetime.lock(); lease && lease->owner)
    {
        auto& state = *lease->owner->impl_;
        if (state.capture_target == impl_->source.target)
        {
            state.capture_target = {};
            state.dragging.reset();
        }
    }

    impl_->release_views();
}

/// @brief Validate unambiguous semantic bindings at an idle boundary.
frame_status drag_drop_session::configure(drag_actions actions, bool keyboard)
{
    if (const auto status = impl_ ? impl_->check(false) : initialization_; !status)
    {
        return status;
    }

    if (impl_->open || impl_->feedback.phase != drag_phase::idle)
    {
        return {frame_errc::invalid_state};
    }

    const std::array ids{actions.lift,     actions.confirm, actions.cancel, actions.next,
                         actions.previous, actions.copy,    actions.move};
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        for (std::size_t j = i + 1; j < ids.size(); ++j)
        {
            if (ids[i] && ids[i] == ids[j])
            {
                return {frame_errc::invalid_request};
            }
        }
    }

    impl_->actions = actions;
    impl_->keys = keyboard;
    return {};
}

/// @brief Lease matching open input phases in explicit back-to-front window order.
frame_status drag_drop_session::begin_frame(std::uint64_t frame,
                                            std::span<input_session* const> views)
{
    if (const auto status = impl_ ? impl_->check(false) : initialization_; !status)
    {
        return status;
    }

    if (impl_->open || !frame || frame <= impl_->frame || views.size() > impl_->limits.max_views)
    {
        return {frame_errc::invalid_request};
    }

    for (std::size_t i = 0; i < views.size(); ++i)
    {
        if (!views[i] || !views[i]->impl_)
        {
            return {frame_errc::invalid_request};
        }

        auto& state = *views[i]->impl_;
        if (const auto status = state.open(); !status)
        {
            return status;
        }

        if (state.stage != 2 || state.drag_frame)
        {
            return {frame_errc::invalid_state};
        }

        for (std::size_t j = 0; j < i; ++j)
        {
            if (views[j] == views[i])
            {
                return {frame_errc::invalid_request};
            }
        }
    }

    for (auto* input : views)
    {
        impl_->views.emplace_back(input->impl_->lifetime);
        input->impl_->drag_frame = impl_.get();
    }

    impl_->frame = frame;
    impl_->queries = impl_->packets = 0;
    impl_->open = true;
    if (!impl_)
    {
        return initialization_;
    }

    return impl_->run(
        [&]
        {
            if (impl_->feedback.phase != drag_phase::idle && !impl_->valid_source())
            {
                impl_->cancel(impl_->view(impl_->source) ? drag_cancel_reason::source_unavailable
                                                         : drag_cancel_reason::context_lost);
            }
            else if (impl_->feedback.phase == drag_phase::pending &&
                     !impl_->preflight(impl_->ticket))
            {
                impl_->cancel(drag_cancel_reason::target_unavailable);
            }
            else if (impl_->feedback.phase == drag_phase::dragging && !impl_->feedback.keyboard)
            {
                impl_->point(impl_->feedback.position);
            }
        });
}

/// @brief Release borrowing guards even when an input owner has been retired.
void drag_drop_session::impl::release_views() noexcept
{
    for (const auto& weak : views)
    {
        if (auto lease = weak.lock();
            lease && lease->owner && lease->owner->impl_->drag_frame == this)
        {
            lease->owner->impl_->drag_frame = nullptr;
        }
    }

    views.clear();
    open = false;
}

/// @brief Release every view lease before participants advance their system stages.
frame_status drag_drop_session::end_frame()
{
    if (const auto status = impl_ ? impl_->check() : initialization_; !status)
    {
        return status;
    }

    impl_->release_views();
    return {};
}

/// @brief Validate and route one replayable packet through the window drag state machine.
bool drag_drop_session::process(const input_event& event)
{
    if (!impl_)
    {
        return false;
    }

    bool consumed = false;
    const auto status = impl_->run(
        [&]
        {
            if (!validate_input_events(std::span{&event, 1}))
            {
                impl_->reject(frame_errc::invalid_request);
                return;
            }

            consumed = impl_->process(event);
        });
    return status && consumed;
}

/// @brief Lift a configured source through keyboard or application semantic input.
bool drag_drop_session::lift(input_session& owner, element_handle source, drag_operation preferred)
{
    if (!impl_)
    {
        return false;
    }

    bool consumed = false;
    const auto status = impl_->run(
        [&]
        {
            consumed = impl_->start(impl_->capture(owner, source), preferred, true);
        });
    return status && consumed;
}

/// @brief Visit eligible destinations in deterministic presented order.
frame_status drag_drop_session::next_target(bool previous)
{
    if (!impl_)
    {
        return initialization_;
    }

    return impl_->run(
        [&]
        {
            impl_->next(previous);
        });
}

/// @brief Attempt every terminal cleanup while preserving the first callback failure.
frame_status drag_drop_session::cancel(drag_cancel_reason reason)
{
    if (reason <= drag_cancel_reason::none || reason > drag_cancel_reason::callback_failure)
    {
        return {frame_errc::invalid_request};
    }

    if (!impl_)
    {
        return initialization_;
    }

    return impl_->run(
        [&]
        {
            impl_->cancel(reason);
        });
}

/// @brief Return retained transfer values only while a confirmation ticket is pending.
std::optional<drop_request> drag_drop_session::pending_drop() const
{
    if (!impl_ || !impl_->check())
    {
        return {};
    }

    if (impl_->feedback.phase != drag_phase::pending)
    {
        return {};
    }

    return drop_request{impl_->ticket, impl_->source.target, impl_->target.target, impl_->payload,
                        impl_->feedback.operation};
}

/// @brief Check the exact pending ticket before beginning an atomic application transaction.
bool drag_drop_session::can_commit(std::uint64_t transfer) const
{
    if (!impl_ || !impl_->check())
    {
        return {};
    }

    return impl_->preflight(transfer);
}

/// @brief Record the application outcome before terminal callbacks can fail.
frame_status drag_drop_session::resolve(std::uint64_t transfer, bool committed)
{
    if (const auto status = impl_ ? impl_->check() : initialization_; !status)
    {
        return status;
    }

    if (!transfer || impl_->feedback.phase != drag_phase::pending || transfer != impl_->ticket)
    {
        return {frame_errc::invalid_request};
    }

    if (!impl_)
    {
        return initialization_;
    }

    return impl_->run(
        [&]
        {
            if (!committed)
            {
                impl_->cancel(drag_cancel_reason::rejected);
                return;
            }

            // The app already committed after preflight. Completion errors cannot undo user data.
            impl_->completion = {transfer, true, drag_cancel_reason::none};
            impl_->clear_capture();
            (void)impl_->emit(impl_->target, event_kind::drag_completed);
            (void)impl_->emit(impl_->source, event_kind::drag_completed);
            impl_->reset();
        });
}

/// @brief Observe lightweight render feedback on the owning thread.
drag_feedback drag_drop_session::feedback() const
{
    if (!impl_ || !impl_->check(false))
    {
        return {};
    }

    return impl_->feedback;
}

/// @brief Return a retained immutable payload for owner-side preview and validation messages.
drag_payload drag_drop_session::offered_payload() const
{
    if (!impl_ || !impl_->check(false))
    {
        return {};
    }

    return impl_->payload;
}

/// @brief Observe the last terminal outcome without retaining payload memory.
drag_completion drag_drop_session::completion() const
{
    if (!impl_ || !impl_->check(false))
    {
        return {};
    }

    return impl_->completion;
}

/// @brief Query only from the owner while no drag callback is executing.
frame_status drag_drop_session::status() const noexcept
{
    if (const auto permitted = impl_ ? impl_->check(false) : initialization_; !permitted)
    {
        return permitted;
    }

    return impl_->last;
}
} // namespace atlas::ui
