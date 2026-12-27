/** @file @brief Transactional owner invocation and bounded native/Lua predicate execution. */
#include "domain_state.hpp"
#include <atlas/diagnostics/services.hpp>
#include <limits>

namespace atlas::scripting
{
/// @brief Reserve all fallible work bookkeeping before admitting any model commands.
bool domain::impl::admit_callable(detail::callable_context& context, callable_binding binding,
                                  detail::call_scope& scope)
{
    std::size_t text = 0, bytes = 0;
    for (const auto& command : scope.commands)
    {
        text += detail::payload_bytes(command.arguments) -
                command.arguments.size() * sizeof(mvvm::value);
    }

    for (const auto& request : scope.requests)
    {
        bytes += request.name.size() + detail::payload_bytes(request.arguments);
        text += request.name.size() + detail::payload_bytes(request.arguments) -
                request.arguments.size() * sizeof(mvvm::value);
    }

    if (text > limits.max_text_bytes)
    {
        return false;
    }

    if (scope.requests.empty())
    {
        return scope.commands.empty() || context.model->submit(scope.commands);
    }

    if (scope.requests.size() > std::numeric_limits<std::uint64_t>::max() - context.next_request)
    {
        return false;
    }

    auto next = context.requests;
    auto next_ticket = context.next_request;
    for (auto& request : scope.requests)
    {
        request.id = ++next_ticket;
        next.emplace(request.id, binding);
    }

    const std::lock_guard lock{context.mail->mutex};
    if (context.mail->closed ||
        scope.requests.size() > limits.max_pending_work - context.mail->pending.size() ||
        bytes > context.mail->limit - context.mail->bytes)
    {
        return false;
    }

    context.mail->pending.reserve(limits.max_pending_work);
    if (!scope.commands.empty() && !context.model->submit(scope.commands))
    {
        return false;
    }

    for (auto& request : scope.requests)
    {
        context.mail->pending.push_back(std::move(request));
    }

    context.requests.swap(next);
    context.next_request = next_ticket;
    context.mail->bytes += bytes;
    return true;
}

/// @brief Actions always produce demands; even native implementations cannot mutate through this
/// API.
bool domain::invoke_action(callable_binding binding, std::span<const mvvm::value> arguments)
{
    if (!valid())
    {
        return false;
    }

    auto* entry = impl_->callable(binding);
    auto* context = impl_->callable_context(binding);
    if (!entry || !context || entry->descriptor.kind != callable_kind::action || context->failed ||
        !impl_->frame || context->model->inspect().frame != impl_->frame ||
        context->model->inspect().failed || impl_->callables.calls >= impl_->limits.max_calls)
    {
        return false;
    }

    ++impl_->callables.calls;
    auto values =
        detail::callable_arguments(entry->descriptor, arguments, impl_->limits.max_text_bytes);
    if (!values)
    {
        return false;
    }

    const detail::busy_guard guard{impl_->busy};
    diagnostics::operation_measurement trace{impl_->destinations, {"script.action", "script.cpu"}};
    detail::call_scope scope{*context->model, impl_->limits, false, {}, {}};
    if (entry->module)
    {
        context->vm->callable_scope = &scope;
        const auto result = context->vm->call(entry->descriptor.id, *values, &scope.failure);
        context->vm->callable_scope = nullptr;
        if (!result.empty())
        {
            detail::reject(&scope.failure, "Registered actions must not return values");
        }
    }
    else
    {
        action_context capability{scope};
        entry->action(capability, *values);
    }

    if (!scope.failure && impl_->admit_callable(*context, binding, scope))
    {
        return true;
    }

    trace.fail();
    if (context->vm)
    {
        context->failed = true;
        context->mail->close();
        context->requests.clear();
    }

    diagnostics::write(impl_->destinations, diagnostics::log_level::warning, "scripting.actions",
                       "Registered action failed; staged demands were discarded");
    return false;
}

/// @brief Distinguish a denied predicate from a failed invocation.
script_result<bool> domain::impl::run_condition(callable_binding binding,
                                                std::span<const mvvm::value> arguments)
{
    auto* entry = callable(binding);
    auto* context = callable_context(binding);
    if (!entry || !context || entry->descriptor.kind != callable_kind::condition ||
        context->failed || !frame || context->model->inspect().frame != frame ||
        context->model->inspect().failed || callables.calls >= limits.max_calls)
    {
        script_failure error;
        error.describe("Condition requires an available binding, model frame and call budget");
        return script_result<bool>::failure(error);
    }

    ++callables.calls;
    const auto values =
        detail::callable_arguments(entry->descriptor, arguments, limits.max_text_bytes);
    if (!values)
    {
        return script_result<bool>::failure();
    }

    diagnostics::operation_measurement trace{destinations, {"script.condition", "script.cpu"}};
    detail::call_scope scope{*context->model, limits, true, {}, {}};
    if (!entry->module)
    {
        const condition_context capability{scope};
        bool result = entry->condition(capability, *values);
        if (scope.failure)
        {
            trace.fail();
            return script_result<bool>::failure(*scope.failure);
        }

        return script_result<bool>::success(result);
    }

    context->vm->callable_scope = &scope;
    const auto result = context->vm->call(entry->descriptor.id, *values, &scope.failure);
    context->vm->callable_scope = nullptr;
    if (!scope.failure && result.size() == 1 && std::holds_alternative<bool>(result.front()))
    {
        return script_result<bool>::success(std::get<bool>(result.front()));
    }

    detail::reject(&scope.failure, "Navigation condition must return exactly one boolean");
    trace.fail();
    context->failed = true;
    context->mail->close();
    context->requests.clear();
    return script_result<bool>::failure(*scope.failure);
}

/// @brief Invoke a predicate under the domain reentry guard.
script_result<bool> domain::try_evaluate_condition(callable_binding binding,
                                                   std::span<const mvvm::value> arguments)
{
    if (!valid())
    {
        return script_result<bool>::failure();
    }

    const detail::busy_guard guard{impl_->busy};
    return impl_->run_condition(binding, arguments);
}

/// @brief Deny navigation on either false or an invalid generation.
bool domain::evaluate_condition(callable_binding binding, std::span<const mvvm::value> arguments)
{
    const auto result = try_evaluate_condition(binding, arguments);
    return result.has_value() && *result.value_if();
}
} // namespace atlas::scripting
