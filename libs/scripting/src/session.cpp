/** @file @brief Owner lifecycle, transactional VM reload and explicit model frame boundaries. */
#include "session_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <limits>

namespace atlas::scripting
{
/// @brief Capture a bounded error prefix without relying on interpreter storage or allocation.
void script_failure::describe(std::string_view text) noexcept
{
    size = std::min(text.size(), diagnostic.size());
    std::copy_n(text.begin(), size, diagnostic.begin());
}

/// @brief Reject foreign owner, closed state and reentrant operations before mutation.
bool session::impl::available() const noexcept
{
    return owner == std::this_thread::get_id() && model && !busy && !delivering && !closed &&
           (!interpreter || (!interpreter->executing && !interpreter->dispatching));
}

/// @brief Release all model subscriptions before replacing their interpreter generation.
void session::impl::detach()
{
    listener_changes.clear();
    for (const auto& watch : watches)
    {
        watch.source->unsubscribe(watch.token);
    }

    watches.clear();
}

/// @brief Latch script failure and cancel outstanding native work without undoing committed state.
void session::impl::fail()
{
    vm->commands.clear();
    vm->requests.clear();
    vm->listeners.clear();
    stats.failed = true;
    mail->close();
    diagnostics::write(destinations, diagnostics::log_level::warning, "scripting",
                       "behavior failed; reload required; prior committed model state retained");
}

/// @brief Validate limits and retain the composition-root model, allocator and diagnostics.
session::session(std::shared_ptr<mvvm::view_model> model, session_limits limits,
                 std::shared_ptr<std::pmr::memory_resource> memory,
                 diagnostics::services destinations, script_diagnostics_options script_diagnostics)
    : impl_(std::make_shared<impl>())
{
    if (!model || !model->valid() || !detail::validate_limits(limits))
    {
        return;
    }

    (void)model->description();
    if (!memory)
    {
        memory = {std::pmr::new_delete_resource(), [](std::pmr::memory_resource*)
                  {
                  }};
    }

    impl_->model = std::move(model);
    impl_->memory = std::move(memory);
    impl_->limits = std::move(limits);
    impl_->destinations = std::move(destinations);
    impl_->script_diagnostics = std::move(script_diagnostics);
    impl_->watches.reserve(8);
}

/// @brief Require owner-thread quiescence before cancelling work and releasing interpreter state.
session::~session()
{
    if (!shutdown())
    {
        std::terminate();
    }
}

/// @brief Prepare a candidate interpreter before retiring the current healthy generation.
bool session::valid() const noexcept
{
    return impl_->available();
}

/// @brief Load and publish only a completely initialized handler generation.
bool session::load(std::string_view source, std::string_view source_name)
{
    return try_load(source, source_name).has_value();
}

/// @brief Report VM failures without retiring healthy subscriptions or work.
script_result<void> session::try_load(std::string_view source,
                                      std::string_view source_name) noexcept
{
    return detail::checked_operation<void>(
        [&](detail::failure_slot failure)
        {
            load_candidate(source, source_name, failure);
        });
}

/// @brief Only a fully initialized generation may replace the active interpreter.
void session::load_candidate(std::string_view source, std::string_view source_name,
                             detail::failure_slot failure)
{

    if (!valid())
    {
        detail::reject(failure, "session unavailable");
        return;
    }

    if (source.empty() || source.size() > impl_->limits.max_source_bytes)
    {
        detail::reject(failure, "invalid script source size");
        return;
    }

    if (!mvvm::validate_text(source_name, 1024))
    {
        detail::reject(failure, "invalid source name");
        return;
    }

    if (source_name.empty() || source_name.find_first_of("\r\n") != std::string_view::npos)
    {
        detail::reject(failure, "invalid script source identity");
        return;
    }

    const detail::busy_guard guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations, {"script.load", "script.cpu"}};
    auto identity = impl_->script_owner;
    std::unique_ptr<detail::authored_diagnostics> authored;
    if (impl_->script_diagnostics.enabled)
    {
        if (!identity.instance)
        {
            identity.instance = detail::next_owner_identity();
        }

        if (!identity.instance || identity.generation == std::numeric_limits<std::uint64_t>::max())
        {
            detail::reject(failure, "script diagnostic generations exhausted");
            return;
        }

        ++identity.generation;
        authored = std::make_unique<detail::authored_diagnostics>(detail::authored_diagnostics{
            impl_->destinations.log.get(), impl_->destinations.profile.get(),
            impl_->script_diagnostics.metrics.get(), identity});
    }

    auto candidate = std::make_unique<detail::lua_vm>(impl_->model, impl_->limits, impl_->memory,
                                                      impl_->interpreter, impl_->bindings,
                                                      std::move(authored), failure);
    if (failure && *failure)
    {
        scope.fail();
        return;
    }

    candidate->load(source, source_name, failure);
    if (failure && *failure)
    {
        scope.fail();
        return;
    }

    auto mail = std::make_shared<detail::mailbox>();

    mail->max_text = impl_->limits.max_text_bytes;
    mail->limit = impl_->limits.max_pending_bytes;
    impl_->detach();
    if (impl_->mail)
    {
        impl_->mail->close();
    }

    impl_->vm = std::move(candidate);
    impl_->script_owner = identity;
    impl_->mail = std::move(mail);
    impl_->stats = {};
    diagnostics::write(impl_->destinations, diagnostics::log_level::debug, "scripting",
                       "loaded behavior generation; prior observers and native work retired");
}

/// @brief Admit increasing frames only when the model has the same healthy identity.
bool session::begin_frame(std::uint64_t frame)
{

    if (!valid())
    {
        return false;
    }

    const auto state = impl_->model->inspect();
    if (!impl_->vm || impl_->stats.failed || !frame || frame <= impl_->stats.frame ||
        state.frame != frame || state.failed)
    {
        return false;
    }

    impl_->stats.frame = frame;
    impl_->stats.calls = 0;
    return true;
}

/// @brief Report protected failure before any producer demand can reach the model.
script_result<std::vector<mvvm::value>>
session::try_call(std::string_view handler, std::span<const mvvm::value> arguments,
                  std::span<const mvvm::value_type> result_types,
                  const result_validator& validate) noexcept
{
    return detail::checked_operation<std::vector<mvvm::value>>(
        [&](detail::failure_slot failure)
        {
            return impl_->call(handler, arguments, 0, result_types, validate, failure);
        });
}

/// @brief Cancel transport and release observers without waiting for caller-owned jobs.
bool session::shutdown()
{

    if (impl_->owner != std::this_thread::get_id() || impl_->busy || impl_->delivering)
    {
        return false;
    }

    if (impl_->closed)
    {
        return true;
    }

    const detail::busy_guard guard{impl_->busy};
    impl_->closed = true;
    impl_->detach();
    if (impl_->mail)
    {
        impl_->mail->close();
    }

    impl_->vm.reset();
    diagnostics::write(impl_->destinations, diagnostics::log_level::debug, "scripting",
                       "closed behavior session and cancelled outstanding native work");
    return true;
}

/// @brief Observe owner statistics and locked transport counts without entering Lua.
statistics session::inspect() const
{
    if (!valid())
    {
        return {};
    }

    auto result = impl_->stats;
    if (impl_->vm)
    {
        result.lua_bytes = impl_->vm->memory.used;
        result.lua_peak_bytes = impl_->vm->memory.peak;
    }

    if (impl_->mail)
    {
        const std::lock_guard lock{impl_->mail->mutex};
        result.pending_work = impl_->mail->pending.size();
    }

    return result;
}
} // namespace atlas::scripting
