/** @file @brief Transactional domain instance creation, reload and lifecycle retirement. */
#include "domain_state.hpp"
#include <algorithm>
#include <limits>
#include <set>

namespace atlas::scripting
{
/// @brief Resolve each authored Event and validate its handler before activating the generation.
bool domain::install_event_routes(session& behavior, const behavior_spec& spec, bool active,
                                  detail::failure_slot failure)
{
    if (spec.events.size() > 64 || spec.required_handlers.size() > 4096)
    {
        detail::reject(failure, "Too many authored behavior routes or handlers");
        return false;
    }

    for (const auto& handler : spec.required_handlers)
    {
        if (!mvvm::validate_text(handler, 128))
        {
            detail::reject(failure, "invalid handler");
            return false;
        }

        if (handler.empty() || !behavior.impl_->vm->has(handler))
        {
            detail::reject(failure, "Behavior " + spec.source + " is missing handler " + handler);
            return false;
        }
    }

    std::set<std::tuple<const mvvm::view_model*, std::uint32_t, std::string_view>> seen;
    for (const auto& route : spec.events)
    {
        const auto found = impl_->contexts.find(route.context);
        const auto error = [&](std::string_view reason)
        {
            detail::reject(failure, "Behavior " + spec.source + " route " + route.context + "." +
                                        route.event + " -> " + route.handler + ": " +
                                        std::string{reason});
            return false;
        };
        if (found == impl_->contexts.end())
        {
            return error("Unknown event context");
        }

        const auto& model = found->second;
        const auto slot = model->description().event(route.event);
        if (!slot.schema)
        {
            return error("Unknown event");
        }

        if (!seen.emplace(model.get(), slot.index, route.handler).second)
        {
            return error("Duplicate authored Event route");
        }

        if (active ? !behavior.impl_->watch(slot, route.handler, 0, model, true)
                   : !behavior.impl_->vm->has(route.handler))
        {
            return error("Declared handler is missing");
        }
    }

    return true;
}

/// @brief Append a logical context while sharing the domain's single physical interpreter.
instance_handle domain::create(behavior_spec spec)
{
    std::optional<script_failure> failure;
    return create_candidate(std::move(spec), &failure);
}

/// @brief Carry the caller-owned failure through construction of the shared interpreter.
script_result<instance_handle> domain::try_create(const behavior_spec& spec) noexcept
{
    return detail::checked_operation<instance_handle>(
        [&](detail::failure_slot failure)
        {
            return create_candidate(spec, failure);
        });
}

/// @brief Reserve a generation only after its environment and source have loaded.
instance_handle domain::create_candidate(behavior_spec spec, detail::failure_slot failure)
{
    if (!valid())
    {
        detail::reject(failure, "domain is unavailable");
        return {};
    }

    const auto context = impl_->contexts.find(spec.context);
    const auto source = impl_->sources->find(spec.source);
    if (context == impl_->contexts.end() || source == impl_->sources->end() ||
        impl_->entries.size() >= 1024 ||
        impl_->sequence == std::numeric_limits<std::uint64_t>::max())
    {
        detail::reject(failure, "unknown source/context or exhausted instance capacity");
        return {};
    }

    const detail::busy_guard guard{impl_->busy};
    auto behavior = std::make_shared<session>(context->second, impl_->limits, impl_->memory,
                                              impl_->destinations, impl_->script_diagnostics);
    if (!impl_->interpreter)
    {
        impl_->interpreter =
            std::make_shared<detail::lua_host>(impl_->limits, impl_->memory, failure);
    }

    if (*failure)
    {
        impl_->interpreter.reset();
        return {};
    }

    behavior->impl_->interpreter = impl_->interpreter;
    behavior->impl_->script_owner = {impl_->identity, impl_->sequence + 1, 0};
    behavior->impl_->bindings = impl_->snapshot();
    behavior->load_candidate(source->second->text, source->second->source_name, failure);
    if (failure && *failure)
    {
        return {};
    }

    if (!install_event_routes(*behavior, spec, true, failure))
    {
        return {};
    }

    if (impl_->frame)
    {
        if (!behavior->begin_frame(impl_->frame))
        {
            detail::reject(failure, "frame unavailable");
            return {};
        }
    }

    const instance_handle handle{impl_->identity, ++impl_->sequence, 1};
    impl_->entries.push_back({handle, std::move(spec), std::move(behavior)});
    return handle;
}

/// @brief Publish a new generation only after its source has loaded successfully.
instance_handle domain::reload(instance_handle instance)
{
    auto reloaded = try_reload(instance);
    return reloaded.has_value() ? *reloaded.value_if() : instance_handle{};
}

/// @brief Invalid handles and failed candidate loads do not retire the current behavior.
script_result<instance_handle> domain::try_reload(instance_handle instance) noexcept
{
    return detail::checked_operation<instance_handle>(
        [&](detail::failure_slot failure)
        {
            return reload_candidate(instance, failure);
        });
}

/// @brief Stage the full generation before transferring its registration.
instance_handle domain::reload_candidate(instance_handle instance, detail::failure_slot failure)
{
    if (!valid())
    {
        detail::reject(failure, "domain is unavailable");
        return {};
    }

    auto* selected = impl_->find(instance);
    if (!selected)
    {
        detail::reject(failure, "stale instance");
        return {};
    }

    auto& entry = *selected;
    if (entry.identity.generation == std::numeric_limits<std::uint64_t>::max())
    {
        detail::reject(failure, "instance generations exhausted");
        return {};
    }

    const detail::busy_guard guard{impl_->busy};
    const auto found = impl_->sources->find(entry.spec.source);
    if (found == impl_->sources->end())
    {
        detail::reject(failure, "missing source");
        return {};
    }

    const auto& source = found->second;
    auto candidate =
        std::make_shared<session>(entry.behavior->impl_->model, impl_->limits, impl_->memory,
                                  impl_->destinations, impl_->script_diagnostics);
    candidate->impl_->interpreter = impl_->interpreter;
    candidate->impl_->script_owner = {instance.domain, instance.sequence, instance.generation};
    candidate->impl_->bindings = impl_->snapshot();
    candidate->impl_->sequence = entry.behavior->impl_->sequence;
    candidate->load_candidate(source->text, source->source_name, failure);
    if (failure && *failure)
    {
        return {};
    }

    if (!install_event_routes(*candidate, entry.spec, entry.enabled, failure))
    {
        return {};
    }

    if (impl_->frame && entry.enabled)
    {
        if (!candidate->begin_frame(impl_->frame))
        {
            detail::reject(failure, "frame unavailable");
            return {};
        }
    }

    entry.behavior->shutdown();
    entry.behavior = std::move(candidate);
    ++entry.identity.generation;
    return entry.identity;
}

/// @brief Removing an instance retires its subscriptions, native work and Lua registry roots.
bool domain::remove(instance_handle instance)
{

    auto* selected = valid() ? impl_->find(instance) : nullptr;
    if (!selected)
    {
        return false;
    }

    auto& entry = *selected;
    const detail::busy_guard guard{impl_->busy};
    entry.behavior->shutdown();
    std::erase_if(impl_->entries,
                  [&](const auto& candidate)
                  {
                      return candidate.identity == instance;
                  });
    return true;
}

/// @brief Disable preserves local script state but retires all external callbacks and work.
bool domain::set_enabled(instance_handle instance, bool enabled)
{
    auto* selected = valid() ? impl_->find(instance) : nullptr;
    if (!selected)
    {
        return false;
    }

    auto& entry = *selected;
    if (entry.enabled == enabled)
    {
        return true;
    }

    const detail::busy_guard guard{impl_->busy};
    if (!enabled)
    {
        entry.behavior->impl_->detach();
        entry.behavior->impl_->mail->close();
    }
    else
    {
        if (entry.behavior->inspect().failed)
        {
            return false;
        }

        auto mail = std::make_shared<detail::mailbox>();

        mail->max_text = impl_->limits.max_text_bytes;
        mail->limit = impl_->limits.max_pending_bytes;
        entry.behavior->impl_->mail = std::move(mail);
        if (impl_->frame && entry.behavior->inspect().frame < impl_->frame)
        {
            if (!entry.behavior->begin_frame(impl_->frame))
            {
                entry.behavior->impl_->mail->close();
                return false;
            }
        }

        if (!install_event_routes(*entry.behavior, entry.spec, true, nullptr))
        {
            entry.behavior->impl_->detach();
            entry.behavior->impl_->mail->close();
            return false;
        }
    }

    entry.enabled = enabled;
    return true;
}
} // namespace atlas::scripting
