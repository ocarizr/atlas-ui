/** @file @brief Exact UI XML attributes and typed asset references. */
#include "xml_fields.hpp"
#include <set>

namespace atlas::ui_content::detail
{
/// @brief Track the field name and validate required attributes before reading.
pugi::xml_attribute fields::take(const char* name, bool required)
{
    known_.emplace_back(name);
    const auto attribute = node_.attribute(name);
    if (required && !attribute)
    {
        reject();
    }

    return attribute;
}

/// @brief Fixed use-site types are checked before parsing or emitting an ID.
void fields::reference(const char* name, assets::asset_ref& data, assets::asset_type type)
{
    if (reading_)
    {
        const auto parsed = assets::try_parse_id(take(name, true).value());
        if (!parsed.has_value())
        {
            reject();
            return;
        }

        data = {*parsed.value_if(), type};
        return;
    }

    if (data.type != type)
    {
        reject();
        return;
    }

    const auto id = assets::try_format_id(data.id);
    if (!id.has_value())
    {
        reject();
        return;
    }

    node_.append_attribute(name).set_value(id.value_if()->c_str());
}

/// @brief The optional field shares the required reference representation.
void fields::reference(const char* name, std::optional<assets::asset_ref>& data,
                       assets::asset_type type)
{
    if (reading_)
    {
        if (const auto attribute = take(name, false))
        {
            const auto parsed = assets::try_parse_id(attribute.value());
            if (!parsed.has_value())
            {
                reject();
                return;
            }

            data = assets::asset_ref{*parsed.value_if(), type};
        }
    }
    else if (data)
    {
        reference(name, *data, type);
    }
}

/// @brief Every provided attribute must appear exactly once in the declared field set.
bool fields::finish() const
{
    if (!valid_)
    {
        return false;
    }

    if (!reading_)
    {
        return true;
    }

    std::set<std::string_view> seen;
    for (auto attribute : node_.attributes())
    {
        const std::string_view name = attribute.name();
        if (std::ranges::find(known_, name) == known_.end() || !seen.insert(name).second)
        {
            return false;
        }
    }

    return true;
}

/// @brief Permit comments between declarations without ignoring other XML node types.
bool expect_empty(pugi::xml_node node)
{
    for (auto child : node.children())
    {
        if (child.type() != pugi::node_comment)
        {
            return false;
        }
    }

    return true;
}
} // namespace atlas::ui_content::detail
