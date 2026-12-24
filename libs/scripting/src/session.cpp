/** @file @brief Owner lifecycle, transactional VM reload and explicit model frame boundaries. */
#include "session_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/instrumentation.hpp>
#include <limits>
#include <stdexcept>

namespace atlas::scripting
{
/// @brief Reject foreign owner, closed state and reentrant operations before mutation.
void session::impl::check() const
{
    if (owner != std::this_thread::get_id())
    {
        throw std::logic_error("scripting requires its owner thread");
    }

    if (busy || delivering || closed ||
        (interpreter && (interpreter->executing || interpreter->dispatching)))
    {
        throw std::logic_error("scripting is closed or reentrant");
    }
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
    if (!model)
    {
        throw std::invalid_argument("scripting requires a ViewModel");
    }

    detail::validate_limits(limits);

    (void)model->description();
    if (!memory)
    {
        memory = {std::pmr::new_delete_resource(), [](std::pmr::memory_resource*)
                  {
                  }};
    }

    impl_->model = std::move(model);
    impl_->memory = std::move(memory);
    impl_->limits = limits;
    impl_->destinations = std::move(destinations);
    impl_->script_diagnostics = std::move(script_diagnostics);
    impl_->watches.reserve(8);
}

/// @brief Require owner-thread quiescence before cancelling work and releasing interpreter state.
session::~session()
{
    if (impl_->owner != std::this_thread::get_id() || impl_->busy || impl_->delivering)
    {
        std::terminate();
    }

    if (!detail::contain_host(
            [this]
            {
                shutdown();
            }))
    {
        std::terminate();
    }
}

/// @brief Isolate legacy host failures before handing a result back to Lua or a checked caller.
bool detail::contain_host(void (*operation)(void*), void* context) noexcept
{
    try
    {
        operation(context);
    }
    catch (...)
    {
        return false;
    }

    return true;
}

/// @brief Prepare a candidate interpreter before retiring the current healthy generation.
void session::load(std::string_view source, std::string_view source_name)
{
    load_candidate(source, source_name, nullptr);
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
    impl_->check();
    if (source.empty() || source.size() > impl_->limits.max_source_bytes)
    {
        throw std::invalid_argument("invalid script source size");
    }

    mvvm::validate_text(source_name, 1024);
    if (source_name.empty() || source_name.find_first_of("\r\n") != std::string_view::npos)
    {
        throw std::invalid_argument("invalid script source identity");
    }

    const detail::busy_guard guard{impl_->busy};
    const diagnostics::operation_scope scope{impl_->destinations, {"script.load", "script.cpu"}};
    auto identity = impl_->script_owner;
    std::unique_ptr<detail::authored_diagnostics> authored;
    if (impl_->script_diagnostics.enabled)
    {
        if (!identity.instance)
        {
            identity.instance = detail::next_owner_identity();
        }

        if (identity.generation == std::numeric_limits<std::uint64_t>::max())
        {
            throw std::overflow_error("script diagnostic generations exhausted");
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
        return;
    }

    candidate->load(source, source_name, failure);
    if (failure && *failure)
    {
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
void session::begin_frame(std::uint64_t frame)
{
    impl_->check();
    const auto state = impl_->model->inspect();
    if (!impl_->vm || impl_->stats.failed || !frame || frame <= impl_->stats.frame ||
        state.frame != frame || state.failed)
    {
        throw std::logic_error("scripting needs a loaded healthy matching model frame");
    }

    impl_->stats.frame = frame;
    impl_->stats.calls = 0;
}

/// @brief Enter the guarded owner-thread producer boundary; never flush the model implicitly.
std::vector<mvvm::value> session::call(std::string_view handler, std::span<const mvvm::value> args,
                                       std::span<const mvvm::value_type> result_types,
                                       const result_validator& validate)
{
    return impl_->call(handler, args, 0, result_types, validate);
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
void session::shutdown()
{
    if (impl_->owner != std::this_thread::get_id() || impl_->busy || impl_->delivering)
    {
        throw std::logic_error("invalid scripting shutdown owner/reentry");
    }

    if (impl_->closed)
    {
        return;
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
}

/// @brief Observe owner statistics and locked transport counts without entering Lua.
statistics session::inspect() const
{
    impl_->check();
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
