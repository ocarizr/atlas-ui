/** @file @brief Strict XML collection layouts and ordered typed item records. */
#include "content_state.hpp"
#include <charconv>
#include <stdexcept>

namespace atlas::mvvm_content::detail
{
namespace
{
/// @brief Bound metadata before appending another authored element.
void room(std::size_t size, std::size_t maximum)
{
    if (size >= maximum)
    {
        throw std::overflow_error("MVVM XML collection limit exhausted");
    }
}

/// @brief Item fields share the scalar vocabulary with ordinary ViewModel fields.
void read_fields(pugi::xml_node group, mvvm::collection_definition& collection,
                 content_limits limits)
{
    attributes(group, {});
    for (const auto node : children(group))
    {
        if (std::string_view{node.name()} != "Field")
        {
            throw std::invalid_argument("unexpected MVVM item field element");
        }

        room(collection.fields.size(), limits.schema.max_fields);
        attributes(node, {"name", "type", "value"});
        empty(node);
        collection.fields.push_back(
            {required(node, "name"),
             parse_value(parse_type(required(node, "type")), required(node, "value"))});
    }
}

/// @brief Full unsigned keys never pass through a floating point or signed conversion.
void read_items(pugi::xml_node group, mvvm::collection_definition& collection,
                content_limits limits)
{
    attributes(group, {});
    std::size_t values = 0;
    for (const auto node : children(group))
    {
        if (std::string_view{node.name()} != "Item")
        {
            throw std::invalid_argument("unexpected MVVM item element");
        }

        room(collection.items.size(), limits.schema.max_collection_items);
        attributes(node, {"key"});
        const auto text = required(node, "key");
        mvvm::item_record item;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), item.key);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || !item.key)
        {
            throw std::invalid_argument("invalid MVVM item key");
        }

        for (const auto field : children(node))
        {
            if (std::string_view{field.name()} != "Value")
            {
                throw std::invalid_argument("unexpected MVVM item value element");
            }

            room(item.fields.size(), limits.schema.max_fields);
            room(values, limits.schema.max_collection_values);
            ++values;
            attributes(field, {"type", "value"});
            empty(field);
            item.fields.push_back(
                parse_value(parse_type(required(field, "type")), required(field, "value")));
        }

        collection.items.push_back(std::move(item));
    }
}
} // namespace

/// @brief Parse each collection namespace and reject duplicate or unknown subgroups.
void read_collections(pugi::xml_node group, mvvm::definition& result, content_limits limits)
{
    attributes(group, {});
    for (const auto node : children(group))
    {
        if (std::string_view{node.name()} != "Collection")
        {
            throw std::invalid_argument("unexpected MVVM collection element");
        }

        room(result.collections.size(), limits.schema.max_collections);
        attributes(node, {"name"});
        mvvm::collection_definition collection{required(node, "name")};
        bool fields = false, items = false;
        for (const auto child : children(node))
        {
            const std::string_view name = child.name();
            if (name == "Fields" && !fields)
            {
                fields = true;
                read_fields(child, collection, limits);
            }
            else if (name == "Items" && !items)
            {
                items = true;
                read_items(child, collection, limits);
            }
            else
            {
                throw std::invalid_argument("unknown or duplicate MVVM collection group");
            }
        }

        result.collections.push_back(std::move(collection));
    }
}

/// @brief Serialize explicit typed layouts and ordered records without opening a path.
void write_collections(pugi::xml_node root, const mvvm::definition& source)
{
    if (source.collections.empty())
    {
        return;
    }

    auto group = root.append_child("Collections");
    for (const auto& collection : source.collections)
    {
        auto node = group.append_child("Collection");
        node.append_attribute("name").set_value(collection.name.c_str());
        auto fields = node.append_child("Fields");
        for (const auto& field : collection.fields)
        {
            auto child = fields.append_child("Field");
            child.append_attribute("name").set_value(field.name.c_str());
            const auto type = type_name(mvvm::type_of(field.initial));
            child.append_attribute("type").set_value(type.data(), type.size());
            child.append_attribute("value").set_value(value_text(field.initial).c_str());
        }

        auto items = node.append_child("Items");
        for (const auto& item : collection.items)
        {
            auto child = items.append_child("Item");
            child.append_attribute("key").set_value(std::to_string(item.key).c_str());
            for (const auto& field : item.fields)
            {
                auto entry = child.append_child("Value");
                const auto type = type_name(mvvm::type_of(field));
                entry.append_attribute("type").set_value(type.data(), type.size());
                entry.append_attribute("value").set_value(value_text(field).c_str());
            }
        }
    }
}
} // namespace atlas::mvvm_content::detail
