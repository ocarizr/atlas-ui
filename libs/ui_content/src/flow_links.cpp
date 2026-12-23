/** @file @brief Structural validation of Flow ownership, routes and typed guards. */
#include "flow_links.hpp"
#include <algorithm>
#include <array>

namespace atlas::ui_content::detail
{
namespace
{
/// @brief No duplicate declaration can shadow an earlier target.
template <class T>
link_result declarations(const std::vector<T>& records, flow_table<T>& index,
                         std::string_view field)
{
    for (const auto& record : records)
    {
        if (!valid_link_id(record.id))
        {
            return rejected(link_errc::invalid, record.id, field, index.size());
        }

        if (!index.emplace(record.id, &record).second)
        {
            return rejected(link_errc::duplicate, record.id, field, index.size());
        }
    }

    return link_result::success();
}

/// @brief Check ownership independently from legal cycles between navigable screens.
link_result ownership(const flow_document& source, const flow_index& graph, std::size_t index)
{
    const auto& region = source.regions[index];
    const auto initial = graph.screens.find(region.initial);
    if (initial == graph.screens.end())
    {
        return rejected(link_errc::unknown, region.id, "initial", index);
    }

    if (initial->second->region != region.id)
    {
        return rejected(link_errc::invalid, region.id, "initial", index);
    }

    std::array<const flow_region*, 8> parents{};
    auto* current = &region;
    std::size_t depth = 0;
    while (!current->owner.empty())
    {
        if (std::ranges::find(parents, current) != parents.end())
        {
            return rejected(link_errc::cycle, region.id, "owner", index);
        }

        if (depth == parents.size())
        {
            return rejected(link_errc::limit, region.id, "owner", index);
        }

        parents[depth++] = current;
        const auto owner = graph.screens.find(current->owner);
        if (owner == graph.screens.end())
        {
            const auto declaration = static_cast<std::size_t>(current - source.regions.data());
            return rejected(link_errc::unknown, current->id, "owner", declaration);
        }

        current = graph.regions.at(owner->second->region);
    }

    return link_result::success();
}

/// @brief Validate the transition contract without invoking any host condition.
link_result transition(const flow_transition& edge, const flow_index& graph, std::size_t index)
{
    const auto from = graph.screens.find(edge.from);
    if (from == graph.screens.end())
    {
        return rejected(link_errc::unknown, edge.id, "from", index);
    }

    if (edge.operation > flow_operation::close_popup)
    {
        return rejected(link_errc::invalid, edge.id, "operation", index);
    }

    const bool forward = edge.operation == flow_operation::push ||
                         edge.operation == flow_operation::replace ||
                         edge.operation == flow_operation::overlay;
    if (forward == edge.to.empty() || (forward && edge.from == edge.to))
    {
        return rejected(link_errc::invalid, edge.id, "to", index);
    }

    if (forward)
    {
        const auto to = graph.screens.find(edge.to);
        if (to == graph.screens.end())
        {
            return rejected(link_errc::unknown, edge.id, "to", index);
        }

        if (from->second->region != to->second->region)
        {
            return rejected(link_errc::invalid, edge.id, "to", index);
        }
    }

    if (!edge.control.empty() && !valid_link_id(edge.control))
    {
        return rejected(link_errc::invalid, edge.id, "control", index);
    }

    if (edge.control.empty() && edge.action)
    {
        return rejected(link_errc::invalid, edge.id, "action", index);
    }

    if (edge.guard)
    {
        const auto parameter = graph.parameters.find(edge.guard->parameter);
        if (parameter == graph.parameters.end())
        {
            return rejected(link_errc::unknown, edge.id, "guard.parameter", index);
        }

        if (mvvm::type_of(parameter->second->value) != mvvm::type_of(edge.guard->equals))
        {
            return rejected(link_errc::invalid, edge.id, "guard.equals", index);
        }
    }

    return link_result::success();
}

/// @brief Register every kind before following potentially forward references.
link_result collect(const flow_document& source, flow_index& graph)
{
    auto regions = declarations(source.regions, graph.regions, "region.id");
    if (!regions.has_value())
    {
        return regions;
    }

    auto screens = declarations(source.screens, graph.screens, "screen.id");
    if (!screens.has_value())
    {
        return screens;
    }

    auto parameters = declarations(source.parameters, graph.parameters, "parameter.id");
    if (!parameters.has_value())
    {
        return parameters;
    }

    flow_table<flow_transition> transitions;
    return declarations(source.transitions, transitions, "transition.id");
}
} // namespace

/// @brief Report the earliest invalid declaration within each dependency phase.
link_result index_flow(const flow_document& source, flow_index& graph)
{
    if (source.regions.empty() || source.regions.size() > 64 || source.screens.empty() ||
        source.screens.size() > 256 || source.transitions.size() > 1024 ||
        source.parameters.size() > 64)
    {
        return rejected(link_errc::limit, {}, "declarations", 0);
    }

    auto names = collect(source, graph);
    if (!names.has_value())
    {
        return names;
    }

    for (std::size_t i = 0; i < source.screens.size(); ++i)
    {
        const auto& screen = source.screens[i];
        if (!graph.regions.contains(screen.region))
        {
            return rejected(link_errc::unknown, screen.id, "region", i);
        }
    }

    const flow_region* root = nullptr;
    for (std::size_t i = 0; i < source.regions.size(); ++i)
    {
        const auto& region = source.regions[i];
        auto valid = ownership(source, graph, i);
        if (!valid.has_value())
        {
            return valid;
        }

        if (region.owner.empty())
        {
            if (root)
            {
                return rejected(link_errc::duplicate, region.id, "owner", i);
            }

            root = &region;
        }
    }

    for (std::size_t i = 0; i < source.transitions.size(); ++i)
    {
        auto valid = transition(source.transitions[i], graph, i);
        if (!valid.has_value())
        {
            return valid;
        }
    }

    // Keep the root invariant explicit at the traversal boundary.
    if (!root)
    {
        return rejected(link_errc::cycle, source.regions.front().id, "owner", 0);
    }

    const auto paths = walk_flow(source, graph, root->initial, false);
    for (std::size_t i = 0; i < source.screens.size(); ++i)
    {
        const auto& screen = source.screens[i];
        if (!paths.contains(screen.id))
        {
            return rejected(link_errc::unreachable, screen.id, "region", i);
        }
    }

    return link_result::success();
}
} // namespace atlas::ui_content::detail

namespace atlas::ui_content
{
/// @brief No presentation asset or application callback is needed for a link check.
link_result check_flow_links(const flow_document& source)
{
    detail::flow_index graph;
    return detail::index_flow(source, graph);
}
} // namespace atlas::ui_content
