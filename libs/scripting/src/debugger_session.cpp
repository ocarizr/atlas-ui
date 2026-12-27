/** @file @brief Guarded development attachment never exposes a Lua pointer to consumers. */
#include "session_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::scripting
{
/// @brief The linked library, rather than consumer preprocessor flags, owns the capability.
bool session::debugger_available() noexcept
{
#if ATLAS_LUA_DEBUGGER_ENABLED
    return true;
#else
    return false;
#endif
}

/// @brief Attach only to a loaded, healthy owner session outside event dispatch.
script_result<void> session::attach_debugger(debugger_options options) noexcept
{
    if (!impl_->available() || !impl_->vm || impl_->stats.failed)
    {
        return script_result<void>::failure();
    }

    const detail::busy_guard guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations,
                                             {"script.debugger.attach", "script.debugger"}};
    auto attached = impl_->vm->attach(std::move(options));
    if (!attached.has_value())
    {
        return attached;
    }

    diagnostics::write(impl_->destinations, diagnostics::log_level::info, "scripting",
                       "development debugger attached; debug timings include pauses");
    return attached;
}

/// @brief Detach before closing application state; no Lua callback is required.
script_result<void> session::detach_debugger() noexcept
{
    if (!impl_->available())
    {
        return script_result<void>::failure();
    }

    const detail::busy_guard guard{impl_->busy};
    if (impl_->vm)
    {
        impl_->vm->detach();
    }

    diagnostics::write(impl_->destinations, diagnostics::log_level::info, "scripting",
                       "development debugger detached");
    return script_result<void>::success();
}
} // namespace atlas::scripting
