/** @file @brief Persistent application coordinator and bounded snapshot admission. */
#include "loop_state.hpp"
#include <algorithm>

namespace atlas::render_host::detail
{
/// @brief Validate before starting the persistent thread or publishing any borrowed state.
coordinator::coordinator(bool factory, loop_options options, diagnostics::services destinations)
{
    if (!factory || options.capacity == 0 || options.capacity > 64 || options.drain_timeout_ms == 0)
    {
        startup_ = loop_errc::invalid_configuration;
        return;
    }

    impl_.reset(new (std::nothrow) impl{options, std::move(destinations)});
    if (!impl_)
    {
        startup_ = loop_errc::allocation_failed;
    }
}

/// @brief Start with a checked native thread request, borrowing the typed ring until join.
bool coordinator::start(transport& frames, bool allocated) noexcept
{
    if (!allocated)
    {
        startup_ = loop_errc::allocation_failed;
        return false;
    }

    impl_->source = &frames;
    const auto run = [](void* pointer) noexcept
    {
        auto& state = *static_cast<impl*>(pointer);
        state.run(*state.source);
        return 0;
    };
    if (thrd_create(&impl_->thread, run, impl_.get()) != thrd_success)
    {
        startup_ = loop_errc::thread_failed;
        return false;
    }

    impl_->started = true;
    return true;
}

/// @brief Native presentation users must pump before destruction. Always join before freeing slots.
coordinator::~coordinator()
{
    if (impl_ && impl_->started)
    {
        {
            const std::lock_guard lock{impl_->mutex};
            impl_->stopping = true;
            impl_->wake.notify_one();
        }
        thrd_join(impl_->thread, nullptr);
    }
}

/// @brief Never block the message owner or overwrite an accepted snapshot on saturation.
frame_admission coordinator::try_admit(std::uint64_t id,
                                       const std::function<void(std::size_t)>& store) noexcept
{
    if (startup_ != loop_errc::not_ready)
    {
        return frame_admission::unavailable;
    }

    if (!impl_->owns_loop())
    {
        return frame_admission::wrong_owner;
    }

    diagnostics::operation_measurement scope{impl_->destinations,
                                             {"render_host.admit", "host.main"}};
    const std::lock_guard lock{impl_->mutex};
    if (impl_->stopping)
    {
        return frame_admission::closed;
    }

    if (id == 0 || id <= impl_->last_id)
    {
        scope.fail();
        return frame_admission::invalid_id;
    }

    if (impl_->counts.queued == impl_->options.capacity)
    {
        return frame_admission::full;
    }

    impl_->last_id = id;
    store(impl_->tail);
    impl_->tail = (impl_->tail + 1) % impl_->options.capacity;
    ++impl_->counts.accepted;
    ++impl_->counts.queued;
    impl_->counts.peak_queued = std::max(impl_->counts.peak_queued, impl_->counts.queued);
    impl_->wake.notify_one();
    return frame_admission::accepted;
}

/// @brief Close admission while preserving already accepted FIFO order.
bool coordinator::request_stop() noexcept
{
    if (startup_ != loop_errc::not_ready || !impl_->owns_loop())
    {
        return false;
    }

    const std::lock_guard lock{impl_->mutex};
    impl_->stopping = true;
    impl_->wake.notify_one();
    return true;
}

/// @brief Observing completion is safe without acquiring the handoff mutex.
bool coordinator::finished() const noexcept
{
    return startup_ != loop_errc::not_ready || impl_->done.load(std::memory_order_acquire);
}

/// @brief Acquire publication before reading the worker's immutable terminal data.
loop_result coordinator::outcome() const noexcept
{
    if (startup_ != loop_errc::not_ready)
    {
        return loop_result::failure(loop_error{loop_phase::factory, startup_});
    }

    if (!finished())
    {
        return loop_result::failure(loop_error{});
    }

    if (impl_->error.phase != loop_phase::pending)
    {
        return loop_result::failure(impl_->error);
    }

    return loop_result::success();
}

/// @brief Continue servicing native events even after reporting a late drain.
loop_result coordinator::try_stop_and_join(const callback<void>& pump) noexcept
{
    if (startup_ != loop_errc::not_ready)
    {
        return outcome();
    }

    if (!impl_->owns_loop())
    {
        return loop_result::failure(loop_error{loop_phase::drain, loop_errc::wrong_owner});
    }

    if (!pump)
    {
        return loop_result::failure(loop_error{loop_phase::drain, loop_errc::missing_pump});
    }

    diagnostics::operation_measurement scope{impl_->destinations,
                                             {"render_host.drain", "host.main"}};
    request_stop();
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds{impl_->options.drain_timeout_ms};
    while (!finished())
    {
        pump();
        if (!impl_->overdue && std::chrono::steady_clock::now() >= deadline)
        {
            impl_->overdue = true;
            diagnostics::write(impl_->destinations, diagnostics::log_level::critical, "render_host",
                               "Render shutdown deadline exceeded");
        }

        std::this_thread::yield();
    }

    if (impl_->started)
    {
        if (thrd_join(impl_->thread, nullptr) != thrd_success)
        {
            scope.fail();
            return loop_result::failure(loop_error{loop_phase::drain, loop_errc::thread_failed});
        }

        impl_->started = false;
    }

    auto result = outcome();
    if (!result.has_value())
    {
        scope.fail();
        return result;
    }

    if (impl_->overdue)
    {
        scope.fail();
        return loop_result::failure(loop_error{loop_phase::drain, loop_errc::deadline_exceeded});
    }

    return result;
}

/// @brief Statistics are snapshots rather than synchronization guarantees for admission.
loop_statistics coordinator::statistics() const noexcept
{
    if (!impl_)
    {
        return {};
    }

    const std::lock_guard lock{impl_->mutex};
    return impl_->counts;
}
} // namespace atlas::render_host::detail
