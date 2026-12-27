/** @file @brief Frame lifecycle, validation and owner-thread serial dispatch. */
#include "frame_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>

namespace atlas::ui
{
/// @brief No scheduler or worker thread is constructed here.
frame_executor::impl::impl(jobs::job_dispatcher client, frame_limits policy,
                           std::shared_ptr<std::pmr::memory_resource> resource,
                           diagnostics::services services)
    : dispatcher(std::move(client)), limits(policy), memory(std::move(resource)),
      destinations(std::move(services))
{
}

/// @brief Affinity precedes every mutable-state observation, including the sequential path.
frame_status frame_executor::impl::check() const
{
    return !jobs::is_coordinator_thread() || owner != std::this_thread::get_id() || busy
               ? frame_status{frame_errc::wrong_thread}
               : frame_status{};
}

/// @brief Failed or closed frames cannot silently admit later publication.
frame_status frame_executor::impl::validate(std::string_view name) const
{
    if (const auto status = check(); !status)
    {
        return status;
    }

    if (stats.closed || stats.failed)
    {
        return {frame_errc::invalid_state};
    }

    if (name.empty() || name.size() > 64 || name.find_first_not_of(' ') == std::string_view::npos ||
        std::any_of(name.begin(), name.end(),
                    [](unsigned char value)
                    {
                        return value < 32 || value == 127;
                    }))
    {
        return {frame_errc::invalid_request};
    }

    for (const auto& previous : std::span{names}.first(stats.phases))
    {
        if (name == std::string_view{previous.bytes.data(), previous.length})
        {
            return {frame_errc::invalid_request};
        }
    }

    return stats.phases == limits.max_phases ? frame_status{frame_errc::capacity_exceeded}
                                             : frame_status{};
}

/// @brief Admission follows complete preflight and cannot allocate after construction.
phase_identity frame_executor::impl::enter(std::string_view name)
{
    phase_name value;
    std::copy(name.begin(), name.end(), value.bytes.begin());
    value.length = name.size();
    names[stats.phases] = value;
    // Only a complete, joined publication may allow the next phase.
    stats.failed = true;
    ++stats.phases;
    return {stats.frame, stats.phases};
}

/// @brief Preserve the exact scheduler cause for frame and layout consumers.
frame_status frame_status::from_job(const jobs::job_failure& failure) noexcept
{
    switch (failure.code)
    {
        case jobs::job_errc::cancelled:
            return {frame_errc::cancelled, failure};
        case jobs::job_errc::stopped:
            return {frame_errc::stopped, failure};
        case jobs::job_errc::capacity_exceeded:
            return {frame_errc::capacity_exceeded, failure};
        case jobs::job_errc::storage_exhausted:
            return {frame_errc::storage_exhausted, failure};
        default:
            return {frame_errc::callback_failed, failure};
    }
}

/// @brief A callback failure has precedence over cancellation requested during invocation.
frame_status frame_executor::impl::complete(diagnostics::operation_measurement& scope,
                                            jobs::job_result result)
{
    if (const auto* error = result.error_if())
    {
        scope.fail();
        stats.failed = true;
        return frame_status::from_job(*error);
    }

    if (options.cancellation.stop_requested())
    {
        scope.fail();
        stats.failed = true;
        return {frame_errc::cancelled};
    }

    stats.failed = false;
    return {};
}

/// @brief Reject invalid configuration before retaining the injected allocator.
frame_executor::frame_executor(jobs::job_dispatcher dispatcher, frame_limits limits,
                               std::shared_ptr<std::pmr::memory_resource> memory,
                               diagnostics::services destinations)
{
    if (!jobs::is_coordinator_thread())
    {
        initial_ = {frame_errc::wrong_thread};
        return;
    }

    if (limits.max_items == 0 || limits.max_items > 1048576 || limits.max_output_bytes == 0 ||
        limits.max_phases == 0 || limits.max_phases > 64 || limits.max_chunks == 0 ||
        limits.max_chunks > 64 || limits.grain == 0 || limits.min_parallel_items == 0 ||
        limits.assignment > jobs::range_execution::single_task)
    {
        initial_ = {frame_errc::invalid_request};
        return;
    }

    if (!memory)
    {
        memory = {std::pmr::new_delete_resource(), [](std::pmr::memory_resource*)
                  {
                  }};
    }

    impl_ = std::make_unique<impl>(std::move(dispatcher), limits, std::move(memory),
                                   std::move(destinations));
    const impl::guard guard{impl_->busy};
    diagnostics::write(impl_->destinations, diagnostics::log_level::debug, "ui.frame",
                       "executor initialized");
}

/// @brief There is no asynchronous tail to drain; destruction during execution is forbidden.
frame_executor::~frame_executor()
{
    if (!impl_)
    {
        return;
    }

    const impl::guard guard{impl_->busy};
    diagnostics::write(impl_->destinations, diagnostics::log_level::debug, "ui.frame",
                       "executor released");
}

/// @brief A newer frame can recover a failed frame, but cannot silently abandon an open success.
frame_status frame_executor::begin_frame(std::uint64_t frame, jobs::job_options options)
{
    if (const auto status = impl_ ? impl_->check() : initial_; !status)
    {
        return status;
    }

    if (frame == 0 || frame <= impl_->stats.frame)
    {
        return {frame_errc::invalid_request};
    }

    if (!impl_->stats.closed && !impl_->stats.failed)
    {
        return {frame_errc::invalid_state};
    }

    if (!impl_->dispatcher.try_with_options(options))
    {
        return {frame_errc::invalid_request};
    }

    impl_->options = std::move(options);
    impl_->stats = {.frame = frame, .closed = false};
    return {};
}

/// @brief A sync boundary acknowledges only successful completion, not GPU submission/presentation.
frame_status frame_executor::end_frame()
{
    if (const auto status = impl_ ? impl_->check() : initial_; !status)
    {
        return status;
    }

    if (impl_->stats.closed || impl_->stats.failed)
    {
        return {frame_errc::invalid_state};
    }

    impl_->stats.closed = true;
    return {};
}

/// @brief Read observations on the coordinator only.
frame_statistics frame_executor::statistics() const
{
    if (const auto status = impl_ ? impl_->check() : initial_; !status)
    {
        return {.status = status};
    }

    return impl_->stats;
}

/// @brief Serial callbacks may enqueue commands; their external side effects are not rolled back.
frame_status frame_executor::serial(std::string_view name, void* payload,
                                    jobs::job_result (*function)(void*))
{
    if (const auto status = impl_ ? impl_->validate(name) : initial_; !status)
    {
        return status;
    }

    (void)impl_->enter(name);
    const auto& saved = impl_->names[impl_->stats.phases - 1];
    name = {saved.bytes.data(), saved.length};
    const impl::guard guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations, {name, "ui.dispatch"}};
    return impl_->complete(scope, impl_->options.cancellation.stop_requested()
                                      ? jobs::job_result::success()
                                      : function(payload));
}
} // namespace atlas::ui
