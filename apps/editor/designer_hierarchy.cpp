/** @file @brief Filter and traverse the authored hierarchy in stable sibling order. */
#include "designer_hierarchy.hpp"
#include <algorithm>
#include <map>
#include <ranges>
#include <utility>

namespace atlas::editor::designer_hierarchy
{
namespace
{
/// @brief Fold ASCII case for stable matching of type and ID names.
std::string folded(std::string value)
{
    for (auto& ch : value)
    {
        if (ch >= 'A' && ch <= 'Z')
        {
            ch = static_cast<char>(ch + ('a' - 'A'));
        }
    }

    return value;
}
} // namespace

/// @brief Resolve the library label used in controls and payloads.
std::optional<element_type> builtin(std::string_view name)
{
    const auto found = std::ranges::find(element_type_names, name);
    if (found == element_type_names.end())
    {
        return std::nullopt;
    }

    return static_cast<element_type>(found - element_type_names.begin());
}

/// @brief Decode the placement recorded on a hierarchy target.
hierarchy_position position(float value)
{
    if (value < 0)
    {
        return hierarchy_position::before;
    }

    return value > 0 ? hierarchy_position::after : hierarchy_position::inside;
}

/// @brief Show a display name while retaining the ID in the command.
std::string row_label(const ui_content::element& node)
{
    const auto type = node.widget ? "Widget"
                      : std::holds_alternative<ui::leaf_layout>(node.panel) && node.texture
                          ? "Image"
                          : element_type_names.at(node.panel.index());
    return (node.name.empty() ? node.id : node.name) + " [" + type + "]";
}

/// @brief Traverse siblings in authored order and retain ancestors of search matches.
std::vector<hierarchy_row> hierarchy_rows(const ui_content::document& document,
                                          const std::set<std::string, std::less<>>& collapsed,
                                          std::string query)
{
    const auto& elements = document.elements;
    std::map<std::string_view, std::vector<const ui_content::element*>> children;
    for (const auto& element : elements)
    {
        children[element.parent].push_back(&element);
    }

    query = folded(std::move(query));
    std::set<std::string_view> matches;
    if (!query.empty())
    {
        for (const auto& element : elements | std::views::reverse)
        {
            if (matches.contains(element.id) ||
                folded(row_label(element)).find(query) != std::string::npos)
            {
                matches.insert(element.id);
                matches.insert(element.parent);
            }
        }
    }

    std::vector<hierarchy_row> visible;
    std::vector<std::pair<const ui_content::element*, std::size_t>> stack{{&elements.front(), 0}};
    while (!stack.empty())
    {
        const auto [element, depth] = stack.back();
        stack.pop_back();
        if (!query.empty() && !matches.contains(element->id))
        {
            continue;
        }

        const auto group = children.find(element->id);
        visible.emplace_back(element, depth, group != children.end());
        if (group != children.end() && (!query.empty() || !collapsed.contains(element->id)))
        {
            for (auto* child : group->second | std::views::reverse)
            {
                stack.emplace_back(child, depth + 1);
            }
        }
    }

    return visible;
}
} // namespace atlas::editor::designer_hierarchy
