/** @file @brief Persistent outgoing AND/NOT predicates resolve to owner registry generations. */
#include "document_state.hpp"
#include <algorithm>
#include <atlas/editor_flow/inspector.hpp>
#include <cmath>
#include <set>

namespace atlas::editor_flow
{
namespace
{
/// @brief Bound recursive authoring before serialization or copying into runtime bindings.
bool shape(const authored_condition& node, std::size_t depth, std::size_t& count)
{
    if (++count > 256 || depth > 8 || node.arguments.size() > 32 || node.children.size() > 64)
    {
        return {};
    }

    if (!detail::validate_draft_text(node.callable, 128))
    {
        return {};
    }

    if (!detail::validate_draft_text(node.context, 64))
    {
        return {};
    }

    if ((!node.callable.empty() && !node.children.empty()) ||
        (node.callable.empty() && (!node.arguments.empty() || !node.context.empty())))
    {
        return {};
    }

    for (const auto& value : node.arguments)
    {
        if (const auto* text = std::get_if<std::string>(&value))
        {
            if (!detail::validate_draft_text(*text, 4096))
            {
                return {};
            }
        }

        if (const auto* number = std::get_if<double>(&value); number && !std::isfinite(*number))
        {
            return {};
        }
    }

    for (const auto& child : node.children)
    {
        if (!shape(child, depth + 1, count))
        {
            return {};
        }
    }

    return true;
}

/// @brief Unknown or incompatible predicates fail before negation can grant permission.
std::optional<scripting::condition_node>
resolve(const authored_condition& source, scripting::domain& scripts,
        const std::vector<scripting::callable_descriptor>& registry)
{
    scripting::condition_node result;
    result.negate = source.negate;
    result.arguments = source.arguments;
    result.children.reserve(source.children.size());
    if (!source.callable.empty())
    {
        const auto found =
            std::ranges::find(registry, source.callable, &scripting::callable_descriptor::id);
        if (found == registry.end())
        {
            return {};
        }

        if (!validate_arguments(*found, source.arguments))
        {
            return {};
        }

        const auto binding = scripts.bind_callable(source.callable, source.context);
        if (!scripts.callable_current(binding))
        {
            return std::nullopt;
        }

        result.binding = binding;
    }

    for (const auto& child : source.children)
    {
        auto next = resolve(child, scripts, registry);
        if (!next)
        {
            return std::nullopt;
        }

        result.children.push_back(std::move(*next));
    }

    return result;
}
} // namespace

/// @brief Missing registrations remain editable drafts, but route ownership and budgets are exact.
bool validate_conditions(const document& source)
{
    if (source.conditions.size() > 1024)
    {
        return {};
    }

    std::set<std::string_view> routes;
    for (const auto& entry : source.conditions)
    {
        if (!detail::contains(source, {item_kind::transition, entry.transition}) ||
            !routes.insert(entry.transition).second)
        {
            return {};
        }

        std::size_t count = 0;
        if (!shape(entry.expression, 0, count))
        {
            return {};
        }
    }

    return true;
}

/// @brief An explicit apply operation resolves schemas once rather than scanning Lua per frame.
std::optional<std::vector<ui_content::flow_condition_binding>>
resolve_conditions(const document& source, scripting::domain& scripts)
{
    if (!validate_conditions(source))
    {
        return {};
    }

    const auto registry = callable_choices(scripts, scripting::callable_kind::condition);
    std::vector<ui_content::flow_condition_binding> result;
    result.reserve(source.conditions.size());
    for (const auto& entry : source.conditions)
    {
        auto expression = resolve(entry.expression, scripts, registry);
        if (!expression)
        {
            return std::nullopt;
        }

        result.push_back({entry.transition, std::move(*expression)});
    }

    return result;
}
} // namespace atlas::editor_flow
