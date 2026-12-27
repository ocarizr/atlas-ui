/** @file @brief Weak script observers retain no Lua references after reload or teardown. */
#include "session_state.hpp"
#include <algorithm>
#include <limits>

namespace atlas::scripting
{
/// @brief Compile a typed observer with a weak VM owner and retained handler name.
std::uint64_t
session::impl::watch(std::variant<mvvm::field_handle, mvvm::action_handle, mvvm::event_handle> slot,
                     std::string_view handler, std::uint64_t reserved_token,
                     std::shared_ptr<mvvm::view_model> source, bool authored)
{
    if (!available())
    {
        return 0;
    }

    if (!vm || stats.failed || watches.size() == 1024 ||
        (!reserved_token && sequence == std::numeric_limits<std::uint64_t>::max()))
    {
        return {};
    }

    if (!mvvm::validate_text(handler, 128))
    {
        return 0;
    }

    const detail::busy_guard guard{busy};
    if (!vm->has(handler))
    {
        return {};
    }

    if (!source)
    {
        source = model;
    }

    const auto* event = std::get_if<mvvm::event_handle>(&slot);
    if (reserved_token && event &&
        std::ranges::any_of(watches,
                            [&](const auto& existing)
                            {
                                return existing.authored && existing.source == source &&
                                       existing.event && existing.event->schema == event->schema &&
                                       existing.event->index == event->index &&
                                       existing.handler == handler;
                            }))
    {
        // The Lua token owns no registration when the document already delivers this route.
        return reserved_token;
    }

    /// @brief Weak observer prevents the model from extending interpreter lifetime.
    struct listener final : mvvm::observer
    {
        std::weak_ptr<impl> owner; ///< No model/VM ownership cycle.
        std::string handler;       ///< Copied stable handler identity.

        /// @brief Copy values through the protected serial behavior boundary.
        bool on_notify(const mvvm::notification& event, mvvm::view_model&) override
        {
            if (const auto state = owner.lock())
            {
                std::optional<script_failure> failure;
                (void)state->call(handler, event.arguments, 0, {}, {}, &failure);
                return !failure;
            }

            return true;
        }
    };

    auto observer = std::make_shared<listener>();
    observer->owner = shared_from_this();
    observer->handler = handler;
    auto name = std::string{handler};
    watches.reserve(watches.size() + 1);
    const auto token = std::visit(
        [&](auto handle)
        {
            return source->subscribe(handle, observer);
        },
        slot);
    if (!token.sequence)
    {
        return 0;
    }

    const auto identity = reserved_token ? reserved_token : ++sequence;
    watches.push_back({identity, token, std::move(source),
                       event ? std::optional{*event} : std::nullopt, std::move(name), authored});
    return identity;
}

/// @brief Subscribe a resolved model slot to a named protected Lua handler.
std::uint64_t session::watch(mvvm::field_handle field, std::string_view handler)
{
    return impl_->watch(field, handler);
}

/// @brief Subscribe a resolved model slot to a named protected Lua handler.
std::uint64_t session::watch(mvvm::action_handle action, std::string_view handler)
{
    return impl_->watch(action, handler);
}

/// @brief Subscribe a resolved model slot to a named protected Lua handler.
std::uint64_t session::watch(mvvm::event_handle event, std::string_view handler)
{
    return impl_->watch(event, handler);
}

/// @brief Idempotently release a model subscription before script state is destroyed.
bool session::unwatch(std::uint64_t token)
{

    if (!valid())
    {
        return false;
    }

    const detail::busy_guard guard{impl_->busy};
    const auto found = std::find_if(impl_->watches.begin(), impl_->watches.end(),
                                    [&](const auto& entry)
                                    {
                                        return entry.id == token;
                                    });
    if (found != impl_->watches.end())
    {
        found->source->unsubscribe(found->token);
        impl_->watches.erase(found);
    }

    return true;
}
} // namespace atlas::scripting
