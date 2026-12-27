/** @file @brief Strict XML attributes/elements; DTD, processing instructions and unknown data fail.
 */
#include "content_state.hpp"
#include <algorithm>

namespace atlas::mvvm_content::detail
{
/// @brief Preserve the first cause without retaining the parser's storage.
void xml_reader::reject(pugi::xml_node node, const char* message)
{
    if (!error)
    {
        const auto offset = node.offset_debug();
        error = content_error{content_errc::vocabulary, message,
                              offset > 0 ? static_cast<std::size_t>(offset) : 0};
    }
}

/// @brief Duplicate/unknown attributes cannot silently change authored meaning.
void xml_reader::attributes(pugi::xml_node node, std::initializer_list<std::string_view> allowed)
{
    std::vector<std::string_view> seen;
    for (const auto attribute : node.attributes())
    {
        const std::string_view name = attribute.name();
        if (std::find(allowed.begin(), allowed.end(), name) == allowed.end() ||
            std::find(seen.begin(), seen.end(), name) != seen.end())
        {
            reject(node, "unknown or duplicate MVVM XML attribute");
            return;
        }

        seen.push_back(name);
    }
}

/// @brief Presence and value emptiness are separate for authored text defaults.
std::string xml_reader::required(pugi::xml_node node, const char* name)
{
    const auto attribute = node.attribute(name);
    if (!attribute)
    {
        reject(node, "missing MVVM XML attribute");
        return {};
    }

    return attribute.value();
}

/// @brief Comments and formatting whitespace do not become application data.
std::vector<pugi::xml_node> xml_reader::children(pugi::xml_node node)
{
    if (error)
    {
        return {};
    }

    std::vector<pugi::xml_node> result;
    for (const auto child : node.children())
    {
        if (child.type() == pugi::node_element)
        {
            result.push_back(child);
            continue;
        }

        if (child.type() == pugi::node_comment)
        {
            continue;
        }

        if (child.type() == pugi::node_pcdata &&
            std::string_view{child.value()}.find_first_not_of(" \t\r\n") == std::string_view::npos)
        {
            continue;
        }

        reject(node, "unexpected MVVM XML content");
        return {};
    }

    return result;
}

/// @brief Leaf descriptors cannot hide nested fields or unexpected text.
void xml_reader::empty(pugi::xml_node node)
{
    if (!children(node).empty())
    {
        reject(node, "unexpected nested MVVM XML element");
    }
}
} // namespace atlas::mvvm_content::detail
