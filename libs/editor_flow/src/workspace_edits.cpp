/** @file @brief Stable-identity graph mutations with atomic draft validation. */
#include "document_state.hpp"
#include <algorithm>
#include <atlas/editor_flow/workspace.hpp>
#include <set>

namespace atlas::editor_flow
{
namespace
{
/// @brief Resolve a declaration by persistent ID, never by vector offset.
template <class T> auto* find_item(T& values, std::string_view id)
{
    using record = typename std::remove_cv_t<T>::value_type; ///< Stored declaration.
    const auto found = std::ranges::find(values, id, &record::id);
    return found == values.end() ? nullptr : &*found;
}

/// @brief Menu roots and submenu regions offer only compatible destination asset families.
bool compatible(const document& source, const ui_content::flow_screen& node)
{
    const auto found =
        std::ranges::find(source.graph.regions, node.region, &ui_content::flow_region::id);
    if (found == source.graph.regions.end())
    {
        return false;
    }

    const auto& region = *found;
    if (node.asset.type == assets::asset_type::widget ||
        (!region.owner.empty() && node.asset.type != assets::asset_type::submenu) ||
        (region.owner.empty() && node.asset.type != assets::asset_type::menu &&
         node.asset.type != assets::asset_type::popup && node.asset.type != assets::asset_type::ui))
    {
        return false;
    }

    if (node.asset.id != assets::asset_id{})
    {
        return !assets::format_id(node.asset.id).empty();
    }

    return true;
}

/// @brief Only forward history operations carry a destination, in the same region.
bool route_shape(document& source, const ui_content::flow_transition& route)
{
    auto* from_found = find_item(source.graph.screens, route.from);
    if (!from_found)
    {
        return {};
    }

    auto& from = *from_found;
    if (targets_screen(route.operation) && !route.to.empty())
    {
        auto* to_found = find_item(source.graph.screens, route.to);
        if (!to_found)
        {
            return {};
        }

        auto& to = *to_found;
        if (from.region != to.region)
        {
            return false;
        }
    }
    else if (!route.to.empty())
    {
        return false;
    }

    return true;
}
} // namespace

/// @brief Identify operations carrying a forward destination.
bool targets_screen(ui_content::flow_operation operation)
{
    using enum ui_content::flow_operation;
    return operation == push || operation == replace || operation == overlay;
}

/// @brief Provide the same route vocabulary in the canvas and Inspector.
std::string_view operation_name(ui_content::flow_operation operation)
{
    constexpr std::array names{"Open with history", "Replace", "Close top", "History Back",
                               "Open popup",        "Reload",  "Exit menu", "Close popup"};
    return names.at(static_cast<std::size_t>(operation));
}

/// @brief Resolve semantic overrides and dynamic destination captions.
std::string workspace::caption(const item_ref& item) const
{
    const auto& source = owner_.current();
    const auto metadata = std::ranges::find(source.layout, item, &item_layout::item);
    if (metadata != source.layout.end() && !metadata->label.empty())
    {
        return metadata->label;
    }

    if (item.kind == item_kind::transition)
    {
        auto* route_found = find_item(source.graph.transitions, item.id);
        if (!route_found)
        {
            return {};
        }

        auto& route = *route_found;
        if (targets_screen(route.operation) && !route.to.empty())
        {
            return caption({item_kind::screen, route.to});
        }

        return std::string{operation_name(route.operation)};
    }

    return item.id;
}

/// @brief Unresolved initial/host values remain editable, but declaration identities stay unique.
bool workspace::add_region(ui_content::flow_region region)
{
    if (!owner_.valid() || gesture_)
    {
        return false;
    }

    auto source = owner_.current();
    source.graph.regions.push_back(std::move(region));
    return owner_.apply(std::move(source));
}

/// @brief Typed asset selection prevents reusable widgets from becoming navigation destinations.
bool workspace::add_screen(ui_content::flow_screen screen, point at, std::string label)
{
    if (!owner_.valid() || gesture_)
    {
        return false;
    }

    auto source = owner_.current();
    if (!compatible(source, screen))
    {
        return false;
    }

    source.layout.push_back(
        {{item_kind::screen, screen.id}, label.empty() ? screen.id : std::move(label), at.x, at.y});
    source.selection = {item_kind::screen, screen.id};
    source.graph.screens.push_back(std::move(screen));
    return owner_.apply(std::move(source));
}

/// @brief Connections use explicit stable route IDs; repeated endpoints remain distinguishable.
bool workspace::connect(ui_content::flow_transition route)
{
    if (!owner_.valid() || gesture_)
    {
        return false;
    }

    auto source = owner_.current();
    if (targets_screen(route.operation) && route.to.empty())
    {
        return false;
    }

    if (!route_shape(source, route))
    {
        return false;
    }

    source.graph.transitions.push_back(std::move(route));
    return owner_.apply(std::move(source));
}

/// @brief Create a stable route using the target's presentation contract.
bool workspace::connect_screens(std::string_view from, std::string_view to)
{
    if (!owner_.valid() || gesture_)
    {
        return false;
    }

    const auto& screens = owner_.current().graph.screens;
    auto* target_found = find_item(screens, to);
    if (!target_found)
    {
        return {};
    }

    auto& target = *target_found;
    const auto* start = find_item(screens, from);
    if (!start || from == to || start->region != target.region)
    {
        return false;
    }

    auto operation = ui_content::flow_operation::push;
    if (target.asset.type == assets::asset_type::popup)
    {
        operation = ui_content::flow_operation::overlay;
    }
    else if (target.asset.type == assets::asset_type::submenu)
    {
        operation = ui_content::flow_operation::replace;
    }

    const auto id = allocate_id("route_");
    if (!connect({id, std::string{from}, std::string{to}, operation}))
    {
        return false;
    }

    if (!select({item_kind::transition, id}))
    {
        return false;
    }

    return true;
}

/// @brief Update internal references before assigning a UI asset.
bool workspace::rekey_screen(std::string_view id, std::string key)
{
    if (!owner_.valid() || gesture_)
    {
        return false;
    }

    auto source = owner_.current();
    auto* screen_found = find_item(source.graph.screens, id);
    if (!screen_found)
    {
        return {};
    }

    auto& screen = *screen_found;
    if (screen.asset.id != assets::asset_id{})
    {
        return false;
    }

    screen.id = key;
    for (auto& region : source.graph.regions)
    {
        if (region.initial == id)
        {
            region.initial = key;
        }

        if (region.owner == id)
        {
            region.owner = key;
        }
    }

    for (auto& route : source.graph.transitions)
    {
        if (route.from == id)
        {
            route.from = key;
        }

        if (route.to == id)
        {
            route.to = key;
        }
    }

    for (auto& layout : source.layout)
    {
        if (layout.item == item_ref{item_kind::screen, std::string{id}})
        {
            layout.item.id = key;
        }
    }

    source.selection = {item_kind::screen, key};
    if (!owner_.apply(std::move(source)))
    {
        return false;
    }

    if (!select({item_kind::screen, std::move(key)}))
    {
        return false;
    }

    return true;
}

/// @brief Region ownership and host-element names are independent editable fields.
bool workspace::update_region(ui_content::flow_region region)
{
    if (!owner_.valid() || gesture_)
    {
        return false;
    }

    auto source = owner_.current();
    auto* record = find_item(source.graph.regions, region.id);
    if (!record)
    {
        return false;
    }

    *record = std::move(region);
    return owner_.apply(std::move(source));
}

/// @brief A replacement asset preserves the graph screen identity and every referring route.
bool workspace::update_screen(ui_content::flow_screen screen)
{
    if (!owner_.valid() || gesture_)
    {
        return false;
    }

    auto source = owner_.current();
    if (!compatible(source, screen))
    {
        return false;
    }

    auto* record = find_item(source.graph.screens, screen.id);
    if (!record)
    {
        return false;
    }

    *record = std::move(screen);
    return owner_.apply(std::move(source));
}

/// @brief Inspector edits obey the same region permissions as pointer-created connections.
bool workspace::update_transition(ui_content::flow_transition route)
{
    if (!owner_.valid() || gesture_)
    {
        return false;
    }

    auto source = owner_.current();
    if (!route_shape(source, route))
    {
        return false;
    }

    auto* record = find_item(source.graph.transitions, route.id);
    if (!record)
    {
        return false;
    }

    *record = std::move(route);
    return owner_.apply(std::move(source));
}

/// @brief Display-name edits never rewrite graph identities, asset handles or binding targets.
bool workspace::rename(item_ref item, std::string label)
{
    if (!owner_.valid() || gesture_)
    {
        return false;
    }

    auto source = owner_.current();
    if (!detail::contains(source, item) || item.kind == item_kind::none)
    {
        return false;
    }

    auto found = std::ranges::find(source.layout, item, &item_layout::item);
    if (found == source.layout.end())
    {
        const auto initial = position(item);
        source.layout.push_back({std::move(item), std::move(label), initial.x, initial.y});
    }
    else
    {
        found->label = std::move(label);
    }

    return owner_.apply(std::move(source));
}

/// @brief Delete owned regions/screens recursively and remove only their dangling graph links.
bool workspace::erase_selection()
{
    if (!owner_.valid() || gesture_)
    {
        return false;
    }

    auto source = owner_.current();
    std::set<std::string> screens, regions, routes;
    for (const auto& item : selection())
    {
        if (item.kind == item_kind::screen)
        {
            screens.insert(item.id);
        }

        if (item.kind == item_kind::region)
        {
            regions.insert(item.id);
        }

        if (item.kind == item_kind::transition)
        {
            routes.insert(item.id);
        }
    }

    bool changed;
    do
    {
        const auto count = screens.size() + regions.size();
        for (const auto& region : source.graph.regions)
        {
            if (screens.contains(region.owner))
            {
                regions.insert(region.id);
            }
        }

        for (const auto& screen : source.graph.screens)
        {
            if (regions.contains(screen.region))
            {
                screens.insert(screen.id);
            }
        }

        changed = count != screens.size() + regions.size();
    } while (changed);

    std::erase_if(source.graph.regions,
                  [&](const auto& v)
                  {
                      return regions.contains(v.id);
                  });
    std::erase_if(source.graph.screens,
                  [&](const auto& v)
                  {
                      return screens.contains(v.id);
                  });
    for (const auto& route : source.graph.transitions)
    {
        if (screens.contains(route.from) || screens.contains(route.to))
        {
            routes.insert(route.id);
        }
    }

    std::erase_if(source.graph.transitions,
                  [&](const auto& v)
                  {
                      return routes.contains(v.id);
                  });
    std::erase_if(source.conditions,
                  [&](const auto& v)
                  {
                      return routes.contains(v.transition);
                  });
    for (auto& region : source.graph.regions)
    {
        if (screens.contains(region.initial))
        {
            region.initial.clear();
        }
    }

    std::erase_if(source.layout,
                  [&](const auto& v)
                  {
                      return !detail::contains(source, v.item);
                  });
    source.selection = {};
    if (!owner_.apply(std::move(source)))
    {
        return false;
    }

    selected_.clear();
    return true;
}

/// @brief Runtime-disabled routes remain inspector-visible without permitting other sources.
std::vector<ui_content::flow_transition> workspace::routes(std::string_view source) const
{
    std::vector<ui_content::flow_transition> result;
    for (const auto& route : owner_.current().graph.transitions)
    {
        if (route.from == source)
        {
            result.push_back(route);
        }
    }

    return result;
}
} // namespace atlas::editor_flow
