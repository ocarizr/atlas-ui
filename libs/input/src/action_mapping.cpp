/** @file @brief Copied action maps, deferred context requests and bounded rebinding. */
#include "input_state.hpp"

namespace atlas::input
{
/// @brief Stable storage indexes are resolved only during configuration.
std::size_t input_system::impl::action_index(action_id id) const
{
    const auto it = std::find_if(actions.begin(), actions.end(),
                                 [id](const auto& a)
                                 {
                                     return a.id == id;
                                 });
    return static_cast<std::size_t>(it - actions.begin());
}

/// @brief Enable requests cannot implicitly invent maps.
context_record* input_system::impl::context(context_id id)
{
    const auto it = std::find_if(contexts.begin(), contexts.end(),
                                 [id](const auto& c)
                                 {
                                     return c.id == id;
                                 });
    return it == contexts.end() ? nullptr : it;
}

/// @brief Validate every reference before configuration publication.
input_status input_system::impl::validate_bindings(std::span<const binding> values) const
{
    for (const auto& b : values)
    {
        if (action_index(b.action) == actions.size())
        {
            return input_status::unknown_action;
        }

        if (!b.control.code || b.control.device > device_kind::gamepad ||
            (b.modifier && !b.modifier->valid()))
        {
            return input_status::invalid_binding;
        }
    }

    return input_status::ok;
}

/// @brief Names and immutable processors remain owned after caller metadata disappears.
input_status input_system::define_action(const action_definition& definition)
{
    if (const auto error = impl_ ? impl_->check() : status_; error != input_status::ok)
    {
        return error;
    }

    const impl::guard guard{impl_->busy};
    if (!definition.id || !valid_name(definition.name) ||
        (definition.modifier && !definition.modifier->valid()) ||
        (definition.trigger && !definition.trigger->valid()) ||
        definition.type > value_type::axis2d ||
        std::any_of(impl_->actions.begin(), impl_->actions.end(),
                    [&](const auto& a)
                    {
                        return a.id == definition.id;
                    }))
    {
        return input_status::invalid_action;
    }

    std::array<char, 64> name{};
    std::copy(definition.name.begin(), definition.name.end(), name.begin());
    if (impl_->actions.size() == impl_->limits.max_actions)
    {
        return input_status::action_capacity;
    }

    impl_->actions.push_back(
        {definition.id, name, definition.type, definition.modifier, definition.trigger});
    return input_status::ok;
}

/// @brief Descending priority, then ascending map identity, defines precedence.
input_status input_system::define_context(const context_definition& definition)
{
    if (const auto error = impl_ ? impl_->check() : status_; error != input_status::ok)
    {
        return error;
    }

    const impl::guard guard{impl_->busy};
    if (!definition.id || !valid_name(definition.name) ||
        definition.activation > activation_policy::allow_held ||
        std::any_of(impl_->contexts.begin(), impl_->contexts.end(),
                    [&](const auto& c)
                    {
                        return c.id == definition.id;
                    }))
    {
        return input_status::invalid_context;
    }

    std::array<char, 64> name{};
    std::copy(definition.name.begin(), definition.name.end(), name.begin());
    if (const auto error = impl_->validate_bindings(definition.bindings); error != input_status::ok)
    {
        return error;
    }

    if (impl_->contexts.size() == impl_->limits.max_contexts)
    {
        return input_status::context_capacity;
    }

    if (definition.bindings.size() > impl_->limits.max_bindings - impl_->bindings.size())
    {
        return input_status::binding_capacity;
    }

    impl_->contexts.push_back(
        {definition.id, name, definition.priority, definition.enabled, definition.activation});
    impl_->contexts.back().begin = impl_->bindings.size();
    impl_->contexts.back().count = definition.bindings.size();
    for (const auto& b : definition.bindings)
    {
        impl_->bindings.push_back({definition.id, impl_->action_index(b.action), b});
    }

    impl_->order.push_back(impl_->contexts.size() - 1);
    std::sort(impl_->order.begin(), impl_->order.end(),
              [&](std::size_t a, std::size_t b)
              {
                  const auto& ca = impl_->contexts[a];
                  const auto& cb = impl_->contexts[b];
                  return ca.priority != cb.priority ? ca.priority > cb.priority : ca.id < cb.id;
              });
    return input_status::ok;
}

/// @brief Replacement is atomic; interaction generation advances at the next dispatch.
input_status input_system::rebind(context_id id, std::span<const binding> values)
{
    if (const auto error = impl_ ? impl_->check() : status_; error != input_status::ok)
    {
        return error;
    }

    const impl::guard guard{impl_->busy};
    auto* context = impl_->context(id);
    if (!context)
    {
        return input_status::unknown_context;
    }

    if (const auto error = impl_->validate_bindings(values); error != input_status::ok)
    {
        return error;
    }

    const auto old =
        static_cast<std::size_t>(std::count_if(impl_->bindings.begin(), impl_->bindings.end(),
                                               [id](const auto& b)
                                               {
                                                   return b.context == id;
                                               }));
    if (values.size() > impl_->limits.max_bindings - (impl_->bindings.size() - old))
    {
        return input_status::binding_capacity;
    }

    auto& replacement = impl_->replacement;
    for (const auto& b : impl_->bindings)
    {
        if (b.context != id)
        {
            replacement.push_back(b);
        }
    }

    for (const auto& b : values)
    {
        replacement.push_back({id, impl_->action_index(b.action), b});
    }

    impl_->bindings.swap(replacement);
    replacement.clear();
    context->rearm = true;
    for (auto& c : impl_->contexts)
    {
        const auto first = std::find_if(impl_->bindings.begin(), impl_->bindings.end(),
                                        [&](const auto& b)
                                        {
                                            return b.context == c.id;
                                        });
        c.begin = static_cast<std::size_t>(first - impl_->bindings.begin());
        c.count = static_cast<std::size_t>(std::count_if(first, impl_->bindings.end(),
                                                         [&](const auto& b)
                                                         {
                                                             return b.context == c.id;
                                                         }));
    }

    return input_status::ok;
}

/// @brief Callback demands apply next dispatch, never halfway through the current packet batch.
input_status input_system::request_context(context_id id, bool enabled)
{
    if (const auto error = impl_ ? impl_->check_thread() : status_; error != input_status::ok)
    {
        return error;
    }

    if (impl_->requesting || (impl_->busy && !impl_->delivering))
    {
        return input_status::reentrant;
    }

    const impl::guard guard{impl_->requesting};
    if (!impl_->context(id))
    {
        return input_status::unknown_context;
    }

    const auto it = std::find_if(impl_->pending.begin(), impl_->pending.end(),
                                 [id](const auto& r)
                                 {
                                     return r.context == id;
                                 });
    if (it == impl_->pending.end())
    {
        impl_->pending.push_back({id, enabled});
        return input_status::ok;
    }

    const bool conflict = it->enabled != enabled;
    it->enabled = enabled;
    if (conflict)
    {
        diagnostics::write(impl_->destinations, diagnostics::log_level::warning, "input",
                           "conflicting context requests; last request selected");
    }

    return input_status::ok;
}
} // namespace atlas::input
