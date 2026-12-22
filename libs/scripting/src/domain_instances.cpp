/** @file @brief Transactional domain instance creation, reload and lifecycle retirement. */
#include "domain_state.hpp"
#include <algorithm>
#include <limits>
#include <set>
#include <stdexcept>

namespace atlas::scripting
{
/// @brief Resolve each authored Event and validate its handler before activating the generation.
void domain::install_event_routes(session& behavior, const behavior_spec& spec, bool active)
{
    if (spec.events.size() > 64 || spec.required_handlers.size() > 4096)
    {
        throw std::invalid_argument("Too many authored behavior routes or handlers");
    }

    for (const auto& handler : spec.required_handlers)
    {
        mvvm::validate_text(handler, 128);
        if (handler.empty() || !behavior.impl_->vm->has(handler))
        {
            throw std::invalid_argument("Behavior " + spec.source + " is missing handler " +
                                        handler);
        }
    }

    std::set<std::tuple<const mvvm::view_model*, std::uint32_t, std::string_view>> seen;
    for (const auto& route : spec.events)
    {
        try
        {
            const auto& model = impl_->contexts.at(route.context);
            const auto slot = model->description().event(route.event);
            if (!seen.emplace(model.get(), slot.index, route.handler).second)
            {
                throw std::invalid_argument("Duplicate authored Event route");
            }

            if (active)
            {
                (void)behavior.impl_->watch(slot, route.handler, 0, model, true);
            }
            else if (!behavior.impl_->vm->has(route.handler))
            {
                throw std::invalid_argument("Declared handler is missing");
            }
        }
        catch (const std::logic_error& error)
        {
            throw std::invalid_argument("Behavior " + spec.source + " route " + route.context +
                                        "." + route.event + " -> " + route.handler + ": " +
                                        error.what());
        }
    }
}

/// @brief Append a logical context while sharing the domain's single physical interpreter.
instance_handle domain::create(behavior_spec spec)
{
    return create_candidate(std::move(spec), nullptr);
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
    impl_->check();
    const auto context = impl_->contexts.find(spec.context);
    const auto source = impl_->sources->find(spec.source);
    if (context == impl_->contexts.end() || source == impl_->sources->end() ||
        impl_->entries.size() >= 1024 ||
        impl_->sequence == std::numeric_limits<std::uint64_t>::max())
    {
        throw std::invalid_argument("unknown source/context or exhausted instance capacity");
    }

    const detail::busy_guard guard{impl_->busy};
    auto behavior = std::make_shared<session>(context->second, impl_->limits, impl_->memory,
                                              impl_->destinations, impl_->script_diagnostics);
    if (!impl_->interpreter)
    {
        impl_->interpreter =
            std::make_shared<detail::lua_host>(impl_->limits, impl_->memory, failure);
    }

    behavior->impl_->interpreter = impl_->interpreter;
    behavior->impl_->script_owner = {impl_->identity, impl_->sequence + 1, 0};
    behavior->impl_->bindings = impl_->snapshot();
    behavior->load_candidate(source->second->text, source->second->source_name, failure);
    if (failure && *failure)
    {
        return {};
    }

    install_event_routes(*behavior, spec, true);
    if (impl_->frame)
    {
        behavior->begin_frame(impl_->frame);
    }

    const instance_handle handle{impl_->identity, ++impl_->sequence, 1};
    impl_->entries.push_back({handle, std::move(spec), std::move(behavior)});
    return handle;
}

/// @brief Publish a new generation only after its source has loaded successfully.
instance_handle domain::reload(instance_handle instance)
{
    return reload_candidate(instance, nullptr);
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
    impl_->check();
    auto& entry = impl_->get(instance);
    if (entry.identity.generation == std::numeric_limits<std::uint64_t>::max())
    {
        throw std::overflow_error("instance generations exhausted");
    }

    const detail::busy_guard guard{impl_->busy};
    const auto source = impl_->sources->at(entry.spec.source);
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

    install_event_routes(*candidate, entry.spec, entry.enabled);
    if (impl_->frame && entry.enabled)
    {
        candidate->begin_frame(impl_->frame);
    }

    entry.behavior->shutdown();
    entry.behavior = std::move(candidate);
    ++entry.identity.generation;
    return entry.identity;
}

/// @brief Removing an instance retires its subscriptions, native work and Lua registry roots.
void domain::remove(instance_handle instance)
{
    impl_->check();
    auto& entry = impl_->get(instance);
    const detail::busy_guard guard{impl_->busy};
    entry.behavior->shutdown();
    std::erase_if(impl_->entries,
                  [&](const auto& candidate)
                  {
                      return candidate.identity == instance;
                  });
}

/// @brief Disable preserves local script state but retires all external callbacks and work.
void domain::set_enabled(instance_handle instance, bool enabled)
{
    impl_->check();
    auto& entry = impl_->get(instance);
    if (entry.enabled == enabled)
    {
        return;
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
            throw std::logic_error("failed behavior requires reload before enable");
        }

        auto mail = std::make_shared<detail::mailbox>();

        mail->max_text = impl_->limits.max_text_bytes;
        mail->limit = impl_->limits.max_pending_bytes;
        entry.behavior->impl_->mail = std::move(mail);
        if (impl_->frame && entry.behavior->inspect().frame < impl_->frame)
        {
            entry.behavior->begin_frame(impl_->frame);
        }

        try
        {
            install_event_routes(*entry.behavior, entry.spec, true);
        }
        catch (...)
        {
            entry.behavior->impl_->detach();
            entry.behavior->impl_->mail->close();
            throw;
        }
    }

    entry.enabled = enabled;
}
} // namespace atlas::scripting
