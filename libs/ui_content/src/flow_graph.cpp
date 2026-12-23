/** @file @brief Validate Flow topology, typed guards and bounded structural paths. */
#include "flow_links.hpp"
#include <algorithm>
#include <atlas/ui_content/flow.hpp>
#include <cmath>
#include <deque>
#include <map>
#include <set>

namespace atlas::ui_content
{
namespace
{
/// @brief Validate one exact scalar without coercion.
void validate_value(const mvvm::value& value)
{
    if (const auto* str = std::get_if<std::string>(&value))
    {
        mvvm::validate_text(*str, 4096);
    }

    if (const auto* number = std::get_if<double>(&value); number && !std::isfinite(*number))
    {
        throw std::invalid_argument("Nonfinite flow parameter");
    }
}

/// @brief Keep legacy identity diagnostics for callers that construct a complete Flow.
void require_identity(const link_error& record)
{
    if (record.field.ends_with(".id"))
    {
        throw std::invalid_argument("Invalid or duplicate flow ID: " + record.id);
    }

    if (record.code == link_errc::unknown)
    {
        const auto id = record.id + "." + std::string{record.field};
        throw std::invalid_argument("Unknown flow ID: " + id);
    }
}

/// @brief Each typed submenu region resolves a unique panel in its parent presentation.
template <class Index>
void validate_region_presentation(const flow_region& region, const Index& screens,
                                  std::set<std::pair<std::string, std::string>>& hosts)
{
    if (!region.host.empty() && (!detail::valid_link_id(region.host) || region.owner.empty() ||
                                 !hosts.emplace(region.owner, region.host).second))
    {
        throw std::invalid_argument("Invalid or duplicate Flow submenu host");
    }

    if (screens.at(region.initial)->asset.type == assets::asset_type::popup)
    {
        throw std::invalid_argument("A Flow region cannot start with a popup");
    }
}

/// @brief Reusable widgets are never graph destinations and popup options stay popup-only.
template <class Index>
void validate_screen_presentation(const flow_screen& screen, const Index& regions)
{
    const auto& owner = *regions.at(screen.region);
    const bool submenu = screen.asset.type == assets::asset_type::submenu;
    const bool explicit_menu = screen.asset.type == assets::asset_type::menu;
    if (!assets::is_ui(screen.asset.type) || screen.asset.type == assets::asset_type::widget ||
        (submenu && (owner.owner.empty() || owner.host.empty())) ||
        (explicit_menu && !owner.owner.empty()) ||
        (screen.asset.type != assets::asset_type::popup && screen.popup != popup_overrides{}) ||
        (!screen.focus.empty() && !detail::valid_link_id(screen.focus)))
    {
        throw std::invalid_argument("Flow screen requires a UI asset and valid focus ID");
    }
}

/// @brief Explicit presentation kinds constrain route operations without changing legacy graphs.
template <class Index>
void validate_transition_presentation(const flow_transition& edge, const Index& screens)
{
    const auto& from = *screens.at(edge.from);
    const bool forward = !edge.to.empty();
    if (forward)
    {
        const auto type = screens.at(edge.to)->asset.type;
        if ((type == assets::asset_type::popup && edge.operation != flow_operation::overlay) ||
            (type != assets::asset_type::ui && type != assets::asset_type::popup &&
             edge.operation == flow_operation::overlay))
        {
            throw std::invalid_argument("Popup destinations require an overlay route");
        }
    }

    if ((edge.operation == flow_operation::close_popup &&
         from.asset.type != assets::asset_type::ui &&
         from.asset.type != assets::asset_type::popup) ||
        (edge.operation == flow_operation::exit_menu &&
         from.asset.type == assets::asset_type::popup))
    {
        throw std::invalid_argument("Close operation differs from its presentation scope");
    }
}

/// @brief Resolve presentation roles and defaults only after the graph is linked.
void validate_presentations(const flow_document& source, const detail::flow_index& graph)
{
    std::set<std::pair<std::string, std::string>> hosts;
    for (const auto& region : source.regions)
    {
        validate_region_presentation(region, graph.screens, hosts);
    }

    for (const auto& screen : source.screens)
    {
        validate_screen_presentation(screen, graph.regions);
        (void)assets::format_id(screen.asset.id);
    }

    for (const auto& parameter : source.parameters)
    {
        validate_value(parameter.value);
    }

    for (const auto& edge : source.transitions)
    {
        validate_transition_presentation(edge, graph.screens);
        if (edge.guard)
        {
            validate_value(edge.guard->equals);
        }
    }
}
} // namespace

/// @brief Follow only explicit forward edges and implicit nested initial activation.
detail::flow_paths detail::walk_flow(const flow_document& source, const flow_index& graph,
                                     std::string_view from, bool check_guards)
{
    using path = std::vector<std::string>; ///< Transition IDs in execution order.
    std::map<std::string_view, path> visited{{from, {}}};
    std::deque<std::string_view> pending{from};
    const auto add = [&](std::string_view target, const path& history, std::string_view edge)
    {
        const auto length = history.size() + (edge.empty() ? 0U : 1U);
        const auto found = visited.find(target);
        if (found != visited.end() && found->second.size() <= length)
        {
            return;
        }

        auto& path = visited.insert_or_assign(target, history).first->second;
        if (edge.empty())
        {
            pending.push_front(target);
        }
        else
        {
            path.emplace_back(edge);
            pending.push_back(target);
        }
    };
    while (!pending.empty())
    {
        const auto current = pending.front();
        pending.pop_front();
        const auto& history = visited.at(current);
        for (const auto& region : source.regions)
        {
            if (region.owner == current)
            {
                add(region.initial, history, {});
            }
        }

        for (const auto& edge : source.transitions)
        {
            if (edge.from == current && !edge.to.empty() &&
                (!check_guards ||
                 (edge.enabled &&
                  (!edge.guard ||
                   graph.parameters.at(edge.guard->parameter)->value == edge.guard->equals))))
            {
                add(edge.to, history, edge.id);
            }
        }
    }

    return visited;
}

namespace
{
/// @brief Convert topology failures only at the established throwing API.
void require_topology(const flow_document& source, const link_error& error)
{
    require_identity(error);
    if (error.field == "declarations")
    {
        throw std::invalid_argument("Flow document exceeds its declaration bounds");
    }

    if (error.field == "initial")
    {
        throw std::invalid_argument("Initial screen must belong to its flow region");
    }

    if (error.field == "owner")
    {
        if (error.code == link_errc::duplicate)
        {
            throw std::invalid_argument("Flow requires exactly one viewport region");
        }

        throw std::invalid_argument("Cyclic or excessively nested flow regions");
    }

    if (error.code == link_errc::invalid)
    {
        if (error.field != "guard.equals")
        {
            const auto& edge = source.transitions[error.index];
            throw std::invalid_argument("Invalid flow transition: " + edge.id);
        }

        throw std::invalid_argument("Flow guard type differs from its parameter");
    }

    throw std::invalid_argument(
        "Flow contains screens unreachable from the viewport initial screen");
}

/// @brief Only resolved graphs reach presentation validation or path planning.
void validate_graph(const flow_document& source, detail::flow_index& graph)
{
    const auto links = detail::index_flow(source, graph);
    if (const auto* error = links.error_if())
    {
        require_topology(source, *error);
    }

    validate_presentations(source, graph);
}
} // namespace

/// @brief Validate topology and presentation without constructing a runtime.
void validate_flow(const flow_document& source)
{
    detail::flow_index graph;
    validate_graph(source, graph);
}

/// @brief Keep automated traversal tied to a declared initial guard fixture.
std::vector<std::string> plan_flow_path(const flow_document& source, std::string_view from,
                                        std::string_view to)
{
    detail::flow_index graph;
    validate_graph(source, graph);
    const auto& screens = graph.screens;
    if (!screens.contains(from) || !screens.contains(to))
    {
        throw std::invalid_argument("Unknown flow path endpoint");
    }

    const auto paths = detail::walk_flow(source, graph, from, true);
    const auto found = paths.find(to);
    if (found == paths.end())
    {
        throw std::out_of_range("No forward flow path under declared guard values");
    }

    return found->second;
}

/// @brief Report declared terminal screens independently of dynamic guard values.
std::vector<std::string> flow_dead_ends(const flow_document& source)
{
    validate_flow(source);
    std::vector<std::string> result;
    for (const auto& screen : source.screens)
    {
        if (std::ranges::none_of(source.transitions,
                                 [&](const auto& edge)
                                 {
                                     return edge.from == screen.id && edge.enabled &&
                                            edge.operation != flow_operation::reload;
                                 }))
        {
            result.push_back(screen.id);
        }
    }

    return result;
}
} // namespace atlas::ui_content
