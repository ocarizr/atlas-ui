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
bool validate_value(const mvvm::value& value)
{
    if (const auto* text = std::get_if<std::string>(&value))
    {
        return text->size() <= 4096 && !mvvm::invalid_text_byte(*text);
    }

    const auto* number = std::get_if<double>(&value);
    return !number || std::isfinite(*number);
}

/// @brief Each typed submenu region resolves a unique panel in its parent presentation.
template <class Index>
bool validate_region_presentation(const flow_region& region, const Index& screens,
                                  std::set<std::pair<std::string, std::string>>& hosts)
{
    if (!region.host.empty() && (!detail::valid_link_id(region.host) || region.owner.empty() ||
                                 !hosts.emplace(region.owner, region.host).second))
    {
        return false;
    }

    if (screens.at(region.initial)->asset.type == assets::asset_type::popup)
    {
        return false;
    }

    return true;
}

/// @brief Reusable widgets are never graph destinations and popup options stay popup-only.
template <class Index>
bool validate_screen_presentation(const flow_screen& screen, const Index& regions)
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
        return false;
    }

    return true;
}

/// @brief Explicit presentation kinds constrain route operations without changing legacy graphs.
template <class Index>
bool validate_transition_presentation(const flow_transition& edge, const Index& screens)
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
            return false;
        }
    }

    if ((edge.operation == flow_operation::close_popup &&
         from.asset.type != assets::asset_type::ui &&
         from.asset.type != assets::asset_type::popup) ||
        (edge.operation == flow_operation::exit_menu &&
         from.asset.type == assets::asset_type::popup))
    {
        return false;
    }

    return true;
}

/// @brief Resolve presentation roles and defaults only after the graph is linked.
bool validate_presentations(const flow_document& source, const detail::flow_index& graph)
{
    std::set<std::pair<std::string, std::string>> hosts;
    for (const auto& region : source.regions)
    {
        if (!validate_region_presentation(region, graph.screens, hosts))
        {
            return false;
        }
    }

    for (const auto& screen : source.screens)
    {
        if (!validate_screen_presentation(screen, graph.regions) ||
            (!assets::try_format_id(screen.asset.id).has_value()))
        {
            return false;
        }
    }

    for (const auto& parameter : source.parameters)
    {
        if (!validate_value(parameter.value))
        {
            return false;
        }
    }

    for (const auto& edge : source.transitions)
    {
        if (!validate_transition_presentation(edge, graph.screens) ||
            (edge.guard && !validate_value(edge.guard->equals)))
        {
            return false;
        }
    }

    return true;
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

/// @brief Only complete link tables may enter the presentation validator.
bool detail::valid_flow(const flow_document& source)
{
    flow_index graph;
    return index_flow(source, graph).has_value() && validate_presentations(source, graph);
}

/// @brief Validate topology and presentation without constructing a runtime.
bool validate_flow(const flow_document& source)
{
    return detail::valid_flow(source);
}

/// @brief Keep automated traversal tied to a declared initial guard fixture.
std::optional<std::vector<std::string>> plan_flow_path(const flow_document& source,
                                                       std::string_view from, std::string_view to)
{
    detail::flow_index graph;
    if (!detail::index_flow(source, graph).has_value() || !validate_presentations(source, graph))
    {
        return std::nullopt;
    }

    const auto& screens = graph.screens;
    if (!screens.contains(from) || !screens.contains(to))
    {
        return std::nullopt;
    }

    const auto paths = detail::walk_flow(source, graph, from, true);
    const auto found = paths.find(to);
    if (found == paths.end())
    {
        return std::nullopt;
    }

    return found->second;
}

/// @brief Report declared terminal screens independently of dynamic guard values.
std::vector<std::string> flow_dead_ends(const flow_document& source)
{
    if (!validate_flow(source))
    {
        return {};
    }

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
