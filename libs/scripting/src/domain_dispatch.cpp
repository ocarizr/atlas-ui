/** @file @brief Explicit coordinator phases route ordered domain events through the Lua director.
 */
#include "domain_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::scripting
{
/// @brief Preflight all enabled contexts before admitting the next shared logical frame.
bool domain::begin_frame(std::uint64_t frame)
{
    return try_begin_frame(frame).has_value();
}

/// @brief Check frame monotonicity, pending ingress and every model before publishing.
script_result<void> domain::try_begin_frame(std::uint64_t frame) noexcept
{
    if (!impl_->available() || impl_->message_head != impl_->messages.size() || !frame ||
        frame <= impl_->frame)
    {
        return script_result<void>::failure();
    }

    for (const auto& entry : impl_->entries)
    {
        if (!entry.enabled)
        {
            continue;
        }

        const auto& state = *entry.behavior->impl_;
        const auto model = state.model->inspect();
        if (!state.available() || !state.vm || state.stats.failed || state.stats.frame >= frame ||
            model.frame != frame || model.failed)
        {
            return script_result<void>::failure();
        }
    }

    admit_frame(frame);
    return script_result<void>::success();
}

/// @brief The shared frame changes only after successful preflight.
void domain::admit_frame(std::uint64_t frame)
{
    const detail::busy_guard guard{impl_->busy};
    for (auto& entry : impl_->entries)
    {
        if (entry.enabled)
        {
            entry.behavior->begin_frame(frame);
        }
    }

    impl_->frame = frame;
    impl_->callables.calls = 0;
}

/// @brief Validate ownership and generation before borrowing the session for checked execution.
script_result<std::vector<mvvm::value>> domain::try_call(
    instance_handle instance, std::string_view handler, std::span<const mvvm::value> arguments,
    std::span<const mvvm::value_type> result_types, const result_validator& validate) noexcept
{
    return detail::checked_operation<std::vector<mvvm::value>>(
        [&](detail::failure_slot failure)
        {
            auto* entry = impl_->available() ? impl_->find(instance) : nullptr;
            if (!entry || !entry->enabled)
            {
                failure->emplace().describe("stale, disabled or unavailable behavior");
                return std::vector<mvvm::value>{};
            }

            const detail::busy_guard guard{impl_->busy};
            return entry->behavior->impl_->call(handler, arguments, 0, result_types, validate,
                                                failure);
        });
}

/// @brief Each event observes registration order; completed earlier calls are not rolled back.
bool domain::dispatch(std::string_view handler, std::span<const mvvm::value> arguments)
{
    return try_dispatch(handler, arguments).has_value();
}

/// @brief Preserve the failed callback's cause at the checked coordinator boundary.
script_result<void> domain::try_dispatch(std::string_view handler,
                                         std::span<const mvvm::value> arguments) noexcept
{
    return detail::checked_operation<void>(
        [&](detail::failure_slot failure)
        {
            broadcast(handler, arguments, failure);
        });
}

/// @brief Keep registration order and stop before touching a failed callback's successors.
void domain::broadcast(std::string_view handler, std::span<const mvvm::value> arguments,
                       detail::failure_slot failure)
{
    if (!valid())
    {
        detail::reject(failure, "unavailable domain");
        return;
    }

    const detail::busy_guard guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations,
                                             {"script.domain.dispatch", "script.dispatch"}};
    for (auto& entry : impl_->entries)
    {
        if (entry.enabled)
        {
            entry.behavior->impl_->call(handler, arguments, 0, {}, {}, failure);
            if (failure && *failure)
            {
                scope.fail();
                return;
            }
        }
    }
}

/// @brief Transfer native requests without sharing interpreter state or extending its lifetime.
std::vector<instance_work> domain::take_requests()
{
    if (!valid())
    {
        return {};
    }

    const detail::busy_guard guard{impl_->busy};
    std::vector<instance_work> result;
    for (auto& entry : impl_->entries)
    {
        if (!entry.enabled)
        {
            continue;
        }

        for (auto& work : entry.behavior->take_requests())
        {
            result.push_back({entry.identity, std::move(work)});
        }
    }

    return result;
}

/// @brief Check the entire enabled set before consuming the first unissued ticket.
script_result<std::vector<instance_work>> domain::try_take_requests() noexcept
{
    using requests = script_result<std::vector<instance_work>>; ///< Issued batch or owner failure.
    if (!impl_->available())
    {
        return requests::failure();
    }

    for (const auto& entry : impl_->entries)
    {
        const auto& state = *entry.behavior->impl_;
        if (entry.enabled && (!state.available() || !state.vm || state.stats.failed))
        {
            script_failure failure;
            failure.describe("native requests need a healthy loaded session");
            return requests::failure(failure);
        }
    }

    return requests::success(take_requests());
}

/// @brief Preserve a failed result callback's cause and stop before subsequent instances.
script_result<void> domain::try_deliver_results() noexcept
{
    if (!impl_->available())
    {
        return script_result<void>::failure();
    }

    return detail::checked_operation<void>(
        [&](detail::failure_slot failure)
        {
            const detail::busy_guard guard{impl_->busy};
            for (auto& entry : impl_->entries)
            {
                if (entry.enabled)
                {
                    entry.behavior->drain_results(failure);
                    if (*failure)
                    {
                        return;
                    }
                }
            }
        });
}

/// @brief Domain disposal and instance generation retirement invalidate weak result destinations.
bool domain::deliver_results()
{
    return try_deliver_results().has_value();
}

/// @brief Inspect one exact live instance on its owner thread.
std::optional<statistics> domain::inspect(instance_handle instance) const
{
    auto* entry = valid() ? impl_->find(instance) : nullptr;
    if (!entry)
    {
        return std::nullopt;
    }

    return entry->behavior->inspect();
}

/// @brief Attachment is explicit per instance and retains the domain's physical stack owner.
script_result<void> domain::attach_debugger(instance_handle instance,
                                            debugger_options options) noexcept
{
    auto* entry = impl_->available() ? impl_->find(instance) : nullptr;
    if (!entry)
    {
        return script_result<void>::failure();
    }

    const detail::busy_guard guard{impl_->busy};
    return entry->behavior->attach_debugger(std::move(options));
}

/// @brief Drop only the selected instance's development connection.
script_result<void> domain::detach_debugger(instance_handle instance) noexcept
{
    auto* entry = impl_->available() ? impl_->find(instance) : nullptr;
    if (!entry)
    {
        return script_result<void>::failure();
    }

    const detail::busy_guard guard{impl_->busy};
    return entry->behavior->detach_debugger();
}
} // namespace atlas::scripting
