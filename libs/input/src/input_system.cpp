/** @file @brief Input ownership, bounded admission and explicit recovery. */
#include "input_state.hpp"
#include <cmath>

namespace atlas::input
{
/// @brief Labels are copied and never borrow caller memory.
bool valid_name(std::string_view value)
{
    return !value.empty() && value.size() <= 64 &&
           value.find_first_not_of(' ') != std::string_view::npos &&
           std::none_of(value.begin(), value.end(),
                        [](unsigned char c)
                        {
                            return c < 32 || c == 127;
                        });
}

/// @brief No backend or processor may publish nonfinite components.
bool valid_value(input_value value)
{
    return std::isfinite(value.x) && std::isfinite(value.y);
}

/// @brief Carve all live and preflight ranges from the validated reservation.
input_system::impl::impl(input_limits policy, std::span<std::byte> storage,
                         diagnostics::services services)
    : limits(policy), destinations(std::move(services)), actions(storage, limits.max_actions),
      transitions(storage, 3 * limits.max_actions), contexts(storage, limits.max_contexts),
      order(storage, limits.max_contexts), bindings(storage, limits.max_bindings),
      replacement(storage, limits.max_bindings), controls(storage, limits.max_controls),
      scratch_controls(storage, limits.max_controls), devices(storage, limits.max_devices),
      scratch_devices(storage, limits.max_devices), pending(storage, limits.max_contexts)
{
}

/// @brief Immutable identity is checked before mutable guards.
input_status input_system::impl::check_thread() const
{
    return owner == std::this_thread::get_id() ? input_status::ok : input_status::wrong_thread;
}

/// @brief Configuration and observation cannot reenter processing.
input_status input_system::impl::check() const
{
    if (const auto status = check_thread(); status != input_status::ok)
    {
        return status;
    }

    return busy || requesting ? input_status::reentrant : input_status::ok;
}

/// @brief Bound every dimension before sizing typed slots and their alignment padding.
std::size_t input_system::storage_bytes(input_limits limits) noexcept
{
    if (!limits.max_actions || limits.max_actions > 4096 || !limits.max_contexts ||
        limits.max_contexts > 256 || !limits.max_bindings || limits.max_bindings > 16384 ||
        !limits.max_devices || limits.max_devices > 256 || !limits.max_controls ||
        limits.max_controls > 16384 || !limits.max_events || limits.max_events > 4096 ||
        !limits.max_callbacks || limits.max_callbacks > 1048576)
    {
        return 0;
    }

    return input_list<action_record>::bytes(limits.max_actions) +
           input_list<action_event>::bytes(3 * limits.max_actions) +
           input_list<context_record>::bytes(limits.max_contexts) +
           input_list<std::size_t>::bytes(limits.max_contexts) +
           2 * input_list<binding_record>::bytes(limits.max_bindings) +
           2 * input_list<control_record>::bytes(limits.max_controls) +
           2 * input_list<device_record>::bytes(limits.max_devices) +
           input_list<context_request>::bytes(limits.max_contexts);
}

/// @brief Default storage is acquired without requiring a throwing upstream allocator.
input_system::input_system(input_limits limits, diagnostics::services destinations)
{
    const auto bytes = storage_bytes(limits);
    if (bytes)
    {
        owned_.reset(new (std::nothrow) std::byte[bytes]);
        if (owned_)
        {
            impl_.reset(new (std::nothrow)
                            impl{limits, {owned_.get(), bytes}, std::move(destinations)});
        }

        status_ = impl_ ? input_status::ok : input_status::storage_unavailable;
        if (!impl_)
        {
            owned_.reset();
        }
    }
}

/// @brief Refuse undersized caller storage before constructing any objects in it.
input_system::input_system(input_limits limits, std::span<std::byte> storage,
                           diagnostics::services destinations)
{
    const auto bytes = storage_bytes(limits);
    if (bytes)
    {
        if (storage.size() >= bytes)
        {
            impl_.reset(new (std::nothrow) impl{limits, storage, std::move(destinations)});
        }

        status_ = impl_ ? input_status::ok : input_status::storage_unavailable;
    }
}

/// @brief Query immutable startup state without accessing owner-only data.
input_status input_system::status() const noexcept
{
    return status_;
}

/// @brief No subscription tail survives destruction.
input_system::~input_system()
{
    if (!impl_)
    {
        return;
    }

    if (impl_->owner != std::this_thread::get_id() || impl_->busy || impl_->requesting)
    {
        std::terminate();
    }

    impl_->busy = true;
}

/// @brief Retain definitions while clearing physical/interaction state.
void input_system::impl::neutralize()
{
    transitions.clear();
    controls.clear();
    devices.clear();
    pending.clear();
    for (auto& a : actions)
    {
        a.value = a.sum = {};
        a.active = a.performed = a.rejected = false;
        a.winner = 0;
    }

    for (auto& c : contexts)
    {
        c.rearm = true;
    }
}

/// @brief Client side effects are not rolled back; recovery is explicit.
input_status input_system::impl::fail(input_status cause) noexcept
{
    stats.status = cause;
    stats.failed = true;
    delivering = false;
    listener = nullptr;
    neutralize();
    diagnostics::write(destinations, diagnostics::log_level::warning, "input",
                       "input dispatch failed; explicit reset required");
    return cause;
}

/// @brief Recovery does not silently invoke a faulty observer again.
input_status input_system::reset()
{
    if (const auto result = impl_ ? impl_->check() : status_; result != input_status::ok)
    {
        return result;
    }

    const impl::guard guard{impl_->busy};
    impl_->neutralize();
    impl_->stats.failed = false;
    impl_->stats.status = input_status::ok;
    return input_status::ok;
}

/// @brief Observe on the publishing owner.
input_statistics input_system::statistics() const
{
    if (const auto result = impl_ ? impl_->check() : status_; result != input_status::ok)
    {
        return {.status = result};
    }

    return impl_->stats;
}
} // namespace atlas::input
