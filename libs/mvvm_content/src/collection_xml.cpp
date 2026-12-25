/** @file @brief Strict XML collection layouts and ordered typed item records. */
#include "content_state.hpp"
#include <charconv>

namespace atlas::mvvm_content::detail
{
/// @brief Item fields share the scalar vocabulary with ordinary ViewModel fields.
void xml_reader::read_fields(pugi::xml_node group, std::vector<mvvm::field_definition>& fields)
{
    attributes(group, {});
    for (const auto node : children(group))
    {
        if (std::string_view{node.name()} != "Field")
        {
            reject(node, "unexpected MVVM item field element");
            return;
        }

        if (!room(fields.size(), limits.schema.max_fields))
        {
            return;
        }

        attributes(node, {"name", "type", "value"});
        empty(node);
        fields.push_back({required(node, "name"), parse_value(node)});
        if (error)
        {
            return;
        }
    }
}

/// @brief Full unsigned keys never pass through a floating point or signed conversion.
void xml_reader::read_items(pugi::xml_node group, mvvm::collection_definition& collection)
{
    attributes(group, {});
    std::size_t values = 0;
    for (const auto node : children(group))
    {
        if (std::string_view{node.name()} != "Item")
        {
            reject(node, "unexpected MVVM item element");
            return;
        }

        if (!room(collection.items.size(), limits.schema.max_collection_items))
        {
            return;
        }

        attributes(node, {"key"});
        const auto text = required(node, "key");
        mvvm::item_record item;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), item.key);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || !item.key)
        {
            reject(node, "invalid MVVM item key");
            return;
        }

        for (const auto field : children(node))
        {
            if (std::string_view{field.name()} != "Value")
            {
                reject(field, "unexpected MVVM item value element");
                return;
            }

            if (!room(item.fields.size(), limits.schema.max_fields))
            {
                return;
            }

            if (!room(values, limits.schema.max_collection_values))
            {
                return;
            }

            ++values;
            attributes(field, {"type", "value"});
            empty(field);
            item.fields.push_back(parse_value(field));
            if (error)
            {
                return;
            }
        }

        collection.items.push_back(std::move(item));
    }
}

/// @brief Parse each collection namespace and reject duplicate or unknown subgroups.
void xml_reader::read_collections(pugi::xml_node group, mvvm::definition& result)
{
    attributes(group, {});
    for (const auto node : children(group))
    {
        if (std::string_view{node.name()} != "Collection")
        {
            reject(node, "unexpected MVVM collection element");
            return;
        }

        if (!room(result.collections.size(), limits.schema.max_collections))
        {
            return;
        }

        attributes(node, {"name"});
        mvvm::collection_definition collection{required(node, "name")};
        bool fields = false, items = false;
        for (const auto child : children(node))
        {
            const std::string_view name = child.name();
            if (name == "Fields" && !fields)
            {
                fields = true;
                read_fields(child, collection.fields);
            }
            else if (name == "Items" && !items)
            {
                items = true;
                read_items(child, collection);
            }
            else
            {
                reject(child, "unknown or duplicate MVVM collection group");
                return;
            }
        }

        result.collections.push_back(std::move(collection));
    }
}

/// @brief Serialize explicit typed layouts and ordered records without opening a path.
bool write_collections(pugi::xml_node root, const mvvm::definition& source)
{
    if (source.collections.empty())
    {
        return true;
    }

    auto group = root.append_child("Collections");
    for (const auto& collection : source.collections)
    {
        auto node = group.append_child("Collection");
        if (!node.append_attribute("name").set_value(collection.name.c_str()) ||
            !write_fields(node.append_child("Fields"), collection.fields))
        {
            return false;
        }

        auto items = node.append_child("Items");
        if (!items)
        {
            return false;
        }

        for (const auto& item : collection.items)
        {
            auto child = items.append_child("Item");
            if (!child.append_attribute("key").set_value(std::to_string(item.key).c_str()))
            {
                return false;
            }

            for (const auto& field : item.fields)
            {
                if (!write_scalar(child.append_child("Value"), field))
                {
                    return false;
                }
            }
        }
    }

    return true;
}
} // namespace atlas::mvvm_content::detail
