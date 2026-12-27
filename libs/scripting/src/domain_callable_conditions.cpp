/** @file @brief Preflight every branch before evaluating deterministic bounded AND/NOT groups. */
#include "domain_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::scripting
{
namespace
{
/// @brief A failed leaf short-circuits traversal before any enclosing negation.
template <class Predicate>
script_result<bool> evaluate_group(const condition_node& expression, Predicate predicate)
{
    const auto evaluate = [&](const auto& self, const condition_node& node) -> script_result<bool>
    {
        bool result = true;
        if (node.binding.sequence)
        {
            auto value = predicate(node);
            if (!value.has_value())
            {
                return value;
            }

            result = *value.value_if();
        }
        else
        {
            for (const auto& child : node.children)
            {
                auto value = self(self, child);
                if (!value.has_value())
                {
                    return value;
                }

                if (!*value.value_if())
                {
                    result = false;
                    break;
                }
            }
        }

        return script_result<bool>::success(node.negate ? !result : result);
    };
    return evaluate(evaluate, expression);
}
} // namespace

/// @brief A skipped or negated branch cannot conceal an unknown/stale condition.
condition_evaluation domain::evaluate_conditions(const condition_node& expression)
{
    if (!valid())
    {
        return {condition_status::invalid, "Unavailable domain"};
    }

    const detail::busy_guard guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations,
                                             {"script.conditions", "script.cpu"}};
    std::size_t nodes = 0;
    const auto validate = [&](const auto& self, const condition_node& node,
                              std::size_t depth) -> std::string_view
    {
        if (++nodes > 64 || depth > 8)
        {
            return "Condition group depth/node budget exhausted";
        }

        if (node.binding.sequence)
        {
            if (!node.children.empty())
            {
                return "A condition leaf cannot contain children";
            }

            const auto* entry = impl_->callable(node.binding);
            const auto* context = impl_->callable_context(node.binding);
            if (!entry || !context)
            {
                return "Stale callable binding";
            }

            if (context->failed || !impl_->frame || context->model->inspect().failed ||
                context->model->inspect().frame != impl_->frame)
            {
                return "Condition requires a healthy matching owner/model frame";
            }

            if (entry->descriptor.kind != callable_kind::condition)
            {
                return "An action cannot be used as a navigation condition";
            }

            if (!detail::callable_arguments(entry->descriptor, node.arguments,
                                            impl_->limits.max_text_bytes))
            {
                return "Invalid callable arguments";
            }
        }
        else
        {
            if (node.binding != callable_binding{} || node.children.empty() ||
                !node.arguments.empty())
            {
                return "Condition groups require nonempty children and no arguments";
            }

            for (const auto& child : node.children)
            {
                auto error = self(self, child, depth + 1);
                if (!error.empty())
                {
                    return error;
                }
            }
        }

        return {};
    };
    if (auto error = validate(validate, expression, 0); !error.empty())
    {
        scope.fail();
        return {condition_status::invalid, std::string{error}};
    }

    const auto value = evaluate_group(expression,
                                      [&](const condition_node& node)
                                      {
                                          return impl_->run_condition(node.binding, node.arguments);
                                      });
    if (const auto* error = value.error_if())
    {
        scope.fail();
        diagnostics::write(impl_->destinations, diagnostics::log_level::warning,
                           "scripting.conditions", error->message());
        return {condition_status::failed, std::string{error->message()}};
    }

    return {*value.value_if() ? condition_status::passed : condition_status::blocked, {}};
}
} // namespace atlas::scripting
