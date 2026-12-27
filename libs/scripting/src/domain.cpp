/** @file @brief Domain ownership and monotonic source/context registration. */
#include "domain_state.hpp"
#include <algorithm>
#include <atomic>
#include <limits>

namespace atlas::scripting
{
/// @brief Never wrap domain identities even when domains are created on independent owners.
std::uint64_t detail::next_owner_identity()
{
    static std::atomic<std::uint64_t> next{1};
    auto value = next.load();
    do
    {
        if (value == std::numeric_limits<std::uint64_t>::max())
        {
            return {};
        }
    } while (!next.compare_exchange_weak(value, value + 1));

    return value;
}

/// @brief Retain composition-root infrastructure; session construction validates execution limits.
domain::domain(session_limits limits, std::shared_ptr<std::pmr::memory_resource> memory,
               diagnostics::services destinations, script_diagnostics_options script_diagnostics)
    : impl_(std::make_unique<impl>())
{
    if (!detail::validate_limits(limits))
    {
        impl_->closed = true;
        return;
    }

    impl_->limits = std::move(limits);
    impl_->memory =
        memory
            ? std::move(memory)
            : std::shared_ptr<std::pmr::memory_resource>{std::pmr::new_delete_resource(), [](auto*)
                                                         {
                                                         }};
    impl_->destinations = std::move(destinations);
    impl_->script_diagnostics = std::move(script_diagnostics);
    impl_->identity = detail::next_owner_identity();
    impl_->closed = !impl_->identity;
}

/// @brief Destruction outside the coordinator/dispatch contract is a host programming error.
domain::~domain()
{
    if (!shutdown())
    {
        std::terminate();
    }
}

/// @brief No domain structural operation may reenter the shared physical interpreter.
bool domain::impl::available() const noexcept
{
    return owner == std::this_thread::get_id() && !busy && !closed &&
           (!interpreter || (!interpreter->executing && !interpreter->dispatching));
}

/// @brief Expose domain configuration and coordinator availability.
bool domain::valid() const noexcept
{
    return impl_->available();
}

/// @brief Resolve only live handles from the exact domain and reload generation.
domain::impl::entry* domain::impl::find(instance_handle handle) noexcept
{
    for (auto& entry : entries)
    {
        if (entry.identity == handle)
        {
            return &entry;
        }
    }

    return nullptr;
}

/// @brief Named model contexts retain their independent source-of-truth ownership.
bool domain::bind_context(std::string name, std::shared_ptr<mvvm::view_model> model)
{

    if (!valid())
    {
        return false;
    }

    if (!mvvm::validate_text(name, 128))
    {
        return false;
    }

    if (name.empty() || !model || !model->valid() || impl_->contexts.size() >= 256 ||
        impl_->contexts.contains(name))
    {
        return {};
    }

    (void)model->description();
    impl_->contexts.emplace(std::move(name), std::move(model));
    return true;
}

/// @brief Context retirement keeps repeated widget replacement within live registration bounds.
bool domain::release_context(std::string_view name)
{

    if (impl_->owner != std::this_thread::get_id() || impl_->busy ||
        (impl_->interpreter && (impl_->interpreter->executing || impl_->interpreter->dispatching)))
    {
        return {};
    }

    if (impl_->closed)
    {
        return true;
    }

    const detail::busy_guard guard{impl_->busy};
    std::erase_if(impl_->entries,
                  [name](auto& entry)
                  {
                      if (entry.spec.context != name &&
                          std::ranges::none_of(entry.spec.events,
                                               [name](const auto& route)
                                               {
                                                   return route.context == name;
                                               }))
                      {
                          return false;
                      }

                      entry.behavior->shutdown();
                      return true;
                  });
    std::erase_if(impl_->callables.contexts,
                  [name](const auto& entry)
                  {
                      if (entry.second->name != name)
                      {
                          return false;
                      }

                      entry.second->mail->close();
                      return true;
                  });
    if (const auto found = impl_->contexts.find(name); found != impl_->contexts.end())
    {
        impl_->contexts.erase(found);
    }

    return true;
}

/// @brief Validate source metadata and revision before copying the catalog.
script_result<void> domain::try_register_source(source_asset source) noexcept
{
    if (!impl_->available() || source.identity.size() > 128 || source.source_name.size() > 1024 ||
        mvvm::invalid_text_byte(source.identity) || mvvm::invalid_text_byte(source.source_name))
    {
        return script_result<void>::failure();
    }

    const auto found = impl_->sources->find(source.identity);
    if (source.identity.empty() || !source.revision || source.source_name.empty() ||
        source.source_name.find_first_of("\r\n") != std::string::npos || source.text.empty() ||
        source.text.size() > impl_->limits.max_source_bytes ||
        (found != impl_->sources->end() && source.revision <= found->second->revision) ||
        (found == impl_->sources->end() && impl_->sources->size() >= 256))
    {
        return script_result<void>::failure();
    }

    return detail::checked_operation<void>(
        [&](detail::failure_slot)
        {
            publish_source(std::move(source));
        });
}

/// @brief Publishing bytes does not reload live instances or perform storage access.
bool domain::register_source(source_asset source)
{
    return try_register_source(std::move(source)).has_value();
}

/// @brief Existing behaviors retain their prior immutable catalog snapshot.
void domain::publish_source(source_asset source)
{
    auto retained = std::make_shared<const source_asset>(std::move(source));
    auto next = std::make_shared<impl::source_catalog>(*impl_->sources);
    next->insert_or_assign(retained->identity, retained);
    impl_->sources = std::move(next);
}

/// @brief Cancel all behavior instances without affecting any other domain.
bool domain::shutdown()
{

    if (impl_->owner != std::this_thread::get_id() || impl_->busy)
    {
        return {};
    }

    if (impl_->closed)
    {
        return true;
    }

    if (!valid())
    {
        return false;
    }

    const detail::busy_guard guard{impl_->busy};
    for (auto& entry : impl_->entries)
    {
        entry.behavior->shutdown();
    }

    for (auto& [id, context] : impl_->callables.contexts)
    {
        context->mail->close();
    }

    impl_->callables.contexts.clear();
    impl_->callables.entries.clear();
    impl_->entries.clear();
    impl_->messages.clear();
    impl_->contexts.clear();
    impl_->sources.reset();
    impl_->services.reset();
    impl_->interpreter.reset();
    impl_->closed = true;
    diagnostics::write(impl_->destinations, diagnostics::log_level::debug, "scripting",
                       "closed Lua domain and retired behavior instances");
    return true;
}

/// @brief Aggregate actual physical interpreter memory rather than summing per-instance aliases.
domain_statistics domain::inspect() const
{
    if (!valid())
    {
        return {};
    }

    domain_statistics result{impl_->frame, impl_->entries.size()};
    for (const auto& entry : impl_->entries)
    {
        result.enabled += entry.enabled ? 1 : 0;
    }

    if (impl_->interpreter)
    {
        result.interpreters = 1;
        result.lua_bytes = impl_->interpreter->memory.used;
        result.lua_peak_bytes = impl_->interpreter->memory.peak;
    }

    return result;
}
} // namespace atlas::scripting
