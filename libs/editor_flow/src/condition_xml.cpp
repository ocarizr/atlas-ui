/** @file @brief Strict bounded version 2 outgoing predicate decorators in draft XML. */
#include "xml_fields.hpp"

namespace atlas::editor_flow::detail
{
namespace
{
/// @brief Decode leaf arguments and nested AND groups without unbounded recursion.
std::optional<authored_condition> read_node(pugi::xml_node node, std::size_t depth,
                                            std::size_t& count)
{
    if (++count > 256 || depth > 8)
    {
        return {};
    }

    fields codec{node, true};
    authored_condition result;
    codec.value("callable", result.callable);
    codec.value("context", result.context);
    codec.value("negate", result.negate);
    if (!codec.finish())
    {
        return {};
    }

    for (const auto child : node.children())
    {
        if (child.type() == pugi::node_comment)
        {
            continue;
        }

        if (child.type() != pugi::node_element)
        {
            return {};
        }

        const std::string_view name = child.name();
        if (name == "predicate" && result.children.size() < 64)
        {
            auto next = read_node(child, depth + 1, count);
            if (!next)
            {
                return std::nullopt;
            }

            result.children.push_back(std::move(*next));
        }
        else if (name == "arg" && result.arguments.size() < 32)
        {
            fields argument{child, true};
            scalar_fields(argument, result.arguments.emplace_back());
            if (!argument.finish())
            {
                return {};
            }

            if (!empty(child))
            {
                return {};
            }
        }
        else
        {
            return {};
        }
    }

    return result;
}

/// @brief Emit only persistent values; domain/generation handles never enter XML.
bool write_node(pugi::xml_node node, const authored_condition& source)
{
    auto callable = source.callable;
    auto context = source.context;
    auto negate = source.negate;
    fields codec{node, false};
    codec.value("callable", callable);
    codec.value("context", context);
    codec.value("negate", negate);
    if (!codec.finish())
    {
        return false;
    }

    for (auto value : source.arguments)
    {
        fields arg{node.append_child("arg"), false};
        scalar_fields(arg, value);
        if (!arg.finish())
        {
            return false;
        }
    }

    for (const auto& child : source.children)
    {
        if (!write_node(node.append_child("predicate"), child))
        {
            return {};
        }
    }

    return true;
}
} // namespace

/// @brief A route has one root expression; multiple predicate roots are rejected.
std::optional<transition_conditions> read_conditions(pugi::xml_node node)
{
    fields codec{node, true};
    transition_conditions result;
    codec.value("transition", result.transition);
    if (!codec.finish())
    {
        return {};
    }

    bool found = false;
    std::size_t count = 0;
    for (const auto child : node.children())
    {
        if (child.type() == pugi::node_comment)
        {
            continue;
        }

        if (found || child.type() != pugi::node_element ||
            std::string_view{child.name()} != "predicate")
        {
            return {};
        }

        auto expression = read_node(child, 0, count);
        if (!expression)
        {
            return std::nullopt;
        }

        result.expression = std::move(*expression);
        found = true;
    }

    if (!found)
    {
        return {};
    }

    return result;
}

/// @brief Authoring and recovery share identical condition records.
bool write_conditions(pugi::xml_node root, const transition_conditions& source)
{
    auto node = root.append_child("conditions");
    if (!node.append_attribute("transition").set_value(source.transition.c_str()))
    {
        return false;
    }

    if (!write_node(node.append_child("predicate"), source.expression))
    {
        return {};
    }

    return true;
}
} // namespace atlas::editor_flow::detail
