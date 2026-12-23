/** @file @brief Resolve local links before constructing runtime widgets or loading assets. */
#include "document_links.hpp"
#include "document_validation.hpp"
#include <cmath>

namespace atlas::ui_content::detail
{
namespace
{
/// @brief Match the text and numeric limits used by persisted action constants.
bool valid_argument(const mvvm::value& value)
{
    if (const auto* text = std::get_if<std::string>(&value))
    {
        return text->size() <= 4096 && !mvvm::invalid_text_byte(*text);
    }

    const auto* number = std::get_if<double>(&value);
    return !number || std::isfinite(*number);
}

} // namespace

/// @brief The model schema resolves the named action and its argument types later.
link_result check_actions(const element& node, const model_names& models, std::size_t index)
{
    if (node.actions.size() > 64)
    {
        return rejected(link_errc::limit, node.id, "actions", index);
    }

    for (const auto& route : node.actions)
    {
        if (!models.contains(route.model))
        {
            return rejected(link_errc::unknown, node.id, "action.model", index);
        }

        const auto& action = route.binding;
        if (action.action.empty() || action.action.size() > 128 ||
            mvvm::invalid_text_byte(action.action))
        {
            return rejected(link_errc::invalid, node.id, "action.name", index);
        }

        if (action.arguments.size() > 32 || !std::ranges::all_of(action.arguments, valid_argument))
        {
            return rejected(link_errc::invalid, node.id, "action.arguments", index);
        }

        if (action.event > ui::event_kind::drag_cancelled ||
            action.route > ui::route_phase::bubble ||
            action.input_phase > input::action_phase::cancelled ||
            ((action.event == ui::event_kind::action) != (action.input_action != 0)))
        {
            return rejected(link_errc::invalid, node.id, "action.event", index);
        }
    }

    return link_result::success();
}

/// @brief A dependency chain can span every sibling. Keep the traversal off the call stack.
link_result check_boundaries(const document& source, const locations& seen)
{
    if (std::ranges::none_of(source.elements,
                             [](const auto& node)
                             {
                                 return node.horizontal || node.vertical;
                             }))
    {
        return link_result::success();
    }

    /// @brief Distinguish a shared predecessor from a back edge.
    enum class visit : std::uint8_t
    {
        fresh,   ///< No dependency has followed this node yet.
        active,  ///< Present on the current path.
        complete ///< Both dependencies have been checked.
    };

    /// @brief Resume each parent on its next axis after checking a dependency.
    struct cursor
    {
        std::size_t index; ///< Stable declaration index.
        unsigned axis = 0; ///< Horizontal, then vertical, then return to parent.
    };

    std::vector<visit> marks(source.elements.size(), visit::fresh);
    std::vector<cursor> path;
    for (std::size_t i = 0; i < source.elements.size(); ++i)
    {
        if (marks[i] == visit::complete)
        {
            continue;
        }

        path.push_back({i});
        while (!path.empty())
        {
            auto& current = path.back();
            const auto index = current.index;
            if (current.axis == 2)
            {
                marks[index] = visit::complete;
                path.pop_back();
                continue;
            }

            marks[index] = visit::active;
            const auto& node = source.elements[index];
            const bool horizontal = current.axis++ == 0;
            const auto& edge = horizontal ? node.horizontal : node.vertical;
            if (!edge)
            {
                continue;
            }

            const auto field = horizontal ? "horizontal-boundary" : "vertical-boundary";
            const auto found = seen.find(edge->source);
            if (found == seen.end())
            {
                return rejected(link_errc::unknown, node.id, field, index);
            }

            if (node.parent.empty() || found->second.source->parent != node.parent)
            {
                return rejected(link_errc::invalid, node.id, field, index);
            }

            const auto next = found->second.index;
            if (marks[next] == visit::active)
            {
                return rejected(link_errc::cycle, node.id, field, index);
            }

            if (marks[next] == visit::fresh)
            {
                path.push_back({next});
            }
        }
    }

    return link_result::success();
}

/// @brief Every document needs a root and bounded declarations.
bool within_link_limits(const document& source) noexcept
{
    return !source.elements.empty() && source.elements.size() <= max_elements &&
           source.models.size() <= max_models;
}

/// @brief Only successfully admitted names consume a context slot.
link_result index_model(const std::string& name, model_names& models)
{
    if (!valid_link_id(name))
    {
        return rejected(link_errc::invalid, name, "model.name", models.size());
    }

    if (!models.insert(name).second)
    {
        return rejected(link_errc::duplicate, name, "model.name", models.size());
    }

    return link_result::success();
}

/// @brief Parents precede children, but either axis can reference a later sibling.
link_result index_element(const element& node, locations& seen)
{
    const auto i = seen.size();
    if (!valid_link_id(node.id))
    {
        return rejected(link_errc::invalid, node.id, "id", i);
    }

    const auto parent = seen.find(node.parent);
    if (i == 0 ? !node.parent.empty() : parent == seen.end())
    {
        return rejected(link_errc::unknown, node.id, "parent", i);
    }

    const auto depth = parent == seen.end() ? std::size_t{1} : parent->second.depth + 1;
    if (depth > max_depth)
    {
        return rejected(link_errc::limit, node.id, "parent", i);
    }

    if (!seen.emplace(node.id, location{&node, depth, i}).second)
    {
        return rejected(link_errc::duplicate, node.id, "id", i);
    }

    return link_result::success();
}
} // namespace atlas::ui_content::detail

namespace atlas::ui_content
{
/// @brief Discard the borrowed indexes before returning an owned diagnostic.
link_result check_document_links(const document& source)
{
    if (!detail::within_link_limits(source))
    {
        return detail::rejected(link_errc::limit, {},
                                source.models.size() > detail::max_models ? "models" : "elements",
                                0);
    }

    detail::model_names models;
    for (const auto& model : source.models)
    {
        auto status = detail::index_model(model.name, models);
        if (!status.has_value())
        {
            return status;
        }
    }

    detail::locations seen;
    for (const auto& node : source.elements)
    {
        auto status = detail::index_element(node, seen);
        if (!status.has_value())
        {
            return status;
        }

        auto actions = detail::check_actions(node, models, seen.size() - 1);
        if (!actions.has_value())
        {
            return actions;
        }
    }

    return detail::check_boundaries(source, seen);
}
} // namespace atlas::ui_content
