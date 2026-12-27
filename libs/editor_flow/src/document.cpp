/** @file @brief Graph document validation and explicit runtime import boundary. */
#include "document_state.hpp"
#include <algorithm>
#include <atlas/editor_flow/inspector.hpp>
#include <cmath>
#include <set>

namespace atlas::editor_flow
{
namespace
{
/// @brief Runtime-compatible identity spelling, with empty references allowed only in drafts.
bool identity(std::string_view value, bool optional = false)
{
    if (optional && value.empty())
    {
        return true;
    }

    if (value.empty() || value.size() > 64 ||
        !std::ranges::all_of(value,
                             [](char ch)
                             {
                                 return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                                        (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
                             }))
    {
        return false;
    }

    return true;
}

/// @brief Bound exact scalar values without resolving their runtime dependencies.
bool scalar(const mvvm::value& value)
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
        return false;
    }

    return true;
}

/// @brief Every declaration must have a unique stable ID even while its references are unresolved.
template <class T> bool identities(const std::vector<T>& records)
{
    std::set<std::string_view> ids;
    for (const auto& item : records)
    {
        if (!identity(item.id))
        {
            return {};
        }

        if (!ids.insert(item.id).second)
        {
            return false;
        }
    }

    return true;
}
} // namespace

/// @brief Selection and layout refer to actual declarations rather than dangling runtime links.
bool detail::contains(const document& source, const item_ref& item)
{
    switch (item.kind)
    {
        case item_kind::none:
            return item.id.empty();
        case item_kind::region:
            return std::ranges::find(source.graph.regions, item.id, &ui_content::flow_region::id) !=
                   source.graph.regions.end();
        case item_kind::screen:
            return std::ranges::find(source.graph.screens, item.id, &ui_content::flow_screen::id) !=
                   source.graph.screens.end();
        case item_kind::transition:
            return std::ranges::find(source.graph.transitions, item.id,
                                     &ui_content::flow_transition::id) !=
                   source.graph.transitions.end();
    }

    return false;
}

/// @brief Enforce structural authoring invariants without requiring a complete runtime graph.
bool validate(const document& source)
{
    if (!identity(source.id))
    {
        return false;
    }

    const auto& graph = source.graph;
    if (graph.regions.size() > 64 || graph.screens.size() > 256 ||
        graph.transitions.size() > 1024 || graph.parameters.size() > 64 ||
        source.layout.size() > 1344)
    {
        return false;
    }

    if (!identities(graph.regions) || !identities(graph.screens) ||
        !identities(graph.transitions) || !identities(graph.parameters))
    {
        return false;
    }

    for (const auto& item : graph.regions)
    {
        if (!identity(item.initial, true) || !identity(item.owner, true) ||
            !identity(item.host, true))
        {
            return false;
        }
    }

    for (const auto& item : graph.screens)
    {
        if (!identity(item.region, true) || !identity(item.focus, true) ||
            !assets::is_ui(item.asset.type))
        {
            return false;
        }

        if (item.asset.id != assets::asset_id{} && assets::format_id(item.asset.id).empty())
        {
            return false;
        }
    }

    for (const auto& item : graph.parameters)
    {
        if (!scalar(item.value))
        {
            return false;
        }
    }

    for (const auto& item : graph.transitions)
    {
        if (!identity(item.from, true) || !identity(item.to, true) ||
            !identity(item.control, true) ||
            item.operation > ui_content::flow_operation::close_popup)
        {
            return false;
        }

        if (item.guard && (!identity(item.guard->parameter, true) || !scalar(item.guard->equals)))
        {
            return false;
        }
    }

    std::set<std::pair<item_kind, std::string>> metadata;
    for (const auto& item : source.layout)
    {
        if (!detail::validate_draft_text(item.label, 1024))
        {
            return false;
        }

        if (item.item.kind == item_kind::none || !detail::contains(source, item.item) ||
            !metadata.emplace(item.item.kind, item.item.id).second || !std::isfinite(item.x) ||
            !std::isfinite(item.y) || std::abs(item.x) > 1000000 || std::abs(item.y) > 1000000)
        {
            return false;
        }
    }

    return detail::contains(source, source.selection) && validate_conditions(source);
}

/// @brief Runtime loading remains strict and separate from incomplete authoring XML.
std::optional<document> import_runtime(std::string id, ui_content::xml_source source)
{
    auto graph = ui_content::parse_flow_xml(source);
    if (!graph)
    {
        return std::nullopt;
    }

    document result{std::move(id), std::move(*graph), {}, {}};
    for (std::size_t i = 0; i < result.graph.screens.size(); ++i)
    {
        const auto& screen = result.graph.screens[i];
        const auto row = i / 3;
        result.layout.push_back({{item_kind::screen, screen.id},
                                 screen.id,
                                 24 + static_cast<double>(i % 3) * 245,
                                 24 + static_cast<double>(row) * 104});
    }

    if (!validate(result))
    {
        return {};
    }

    return result;
}
} // namespace atlas::editor_flow
