/** @file @brief Fail-closed adaptation of registry predicates to Flow publication guards. */
#include <algorithm>
#include <atlas/ui_content/flow_conditions.hpp>
#include <map>

namespace atlas::ui_content
{
/// @brief Compile edge lookup once, leaving Lua execution on the viewport coordinator.
flow_guard_evaluator make_flow_guard_evaluator(scripting::domain& scripts,
                                               const flow_document& graph,
                                               std::span<const flow_condition_binding> bindings)
{
    if (bindings.size() > 512)
    {
        return [](const flow_transition&)
        {
            return flow_decision::failure(std::string{"Too many flow condition bindings"});
        };
    }

    std::map<std::string, scripting::condition_node, std::less<>> expressions;
    for (const auto& item : bindings)
    {
        if (item.transition.size() > 64 || mvvm::invalid_text_byte(item.transition) ||
            std::ranges::none_of(graph.transitions,
                                 [&](const auto& edge)
                                 {
                                     return edge.id == item.transition;
                                 }) ||
            item.transition.empty() ||
            !expressions.emplace(item.transition, item.expression).second)
        {
            return [](const flow_transition&)
            {
                return flow_decision::failure(
                    std::string{"Empty or duplicate flow condition edge"});
            };
        }
    }

    auto compiled = std::make_shared<const decltype(expressions)>(std::move(expressions));
    return [&scripts, compiled = std::move(compiled)](const flow_transition& edge)
    {
        const auto found = compiled->find(edge.id);
        if (found == compiled->end())
        {
            return flow_decision::success(true);
        }

        const auto result = scripts.evaluate_conditions(found->second);
        if (result.status == scripting::condition_status::invalid ||
            result.status == scripting::condition_status::failed)
        {
            return flow_decision::failure("Flow condition denied: " + result.diagnostic);
        }

        return flow_decision::success(result.allowed());
    };
}
} // namespace atlas::ui_content
