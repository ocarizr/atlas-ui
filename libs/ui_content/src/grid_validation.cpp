/** @file @brief Authoring rejects invalid grid topology before constructing a live instance. */
#include "document_validation.hpp"
#include <algorithm>
#include <map>

namespace atlas::ui_content::detail
{
/// @brief Group immediate children by their declared parent while preserving declaration order.
bool validate_grids(const document& source)
{
    if (std::ranges::none_of(source.elements,
                             [](const auto& node)
                             {
                                 return node.grid.has_value() ||
                                        std::holds_alternative<ui::grid_layout>(node.panel);
                             }))
    {
        return true;
    }

    std::map<std::string_view, const element*> elements;
    std::map<std::string_view, std::vector<ui::grid_slot>> groups;
    for (const auto& node : source.elements)
    {
        if (const auto* policy = std::get_if<ui::grid_layout>(&node.panel);
            policy && !policy->valid())
        {
            return false;
        }

        if (!elements.emplace(node.id, &node).second)
        {
            return false;
        }

        if (node.parent.empty())
        {
            if (node.grid)
            {
                return false;
            }

            continue;
        }

        const auto found = elements.find(node.parent);
        if (found == elements.end())
        {
            return false;
        }

        const auto* parent = found->second;
        const auto* grid = std::get_if<ui::grid_layout>(&parent->panel);
        if (node.grid && !grid)
        {
            return false;
        }

        if (grid)
        {
            if (node.canvas || node.stack)
            {
                return false;
            }

            groups[node.parent].push_back(node.grid.value_or(ui::grid_slot{}));
        }
    }

    for (auto& [parent, slots] : groups)
    {
        if (!ui::resolve_grid_slots(std::get<ui::grid_layout>(elements.find(parent)->second->panel),
                                    slots, slots))
        {
            return false;
        }
    }

    return true;
}
} // namespace atlas::ui_content::detail
