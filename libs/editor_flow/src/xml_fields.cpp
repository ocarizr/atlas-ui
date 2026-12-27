/** @file @brief Strict XML fields, item references and typed scalar values. */
#include "xml_fields.hpp"

namespace atlas::editor_flow::detail
{
/// @brief Optional policy flags preserve the difference between inheritance and an override.
void fields::optional_bool(const char* name, std::optional<bool>& data)
{
    known_.insert(name);
    if (reading_ && node_.attribute(name))
    {
        data = false;
    }

    if (data)
    {
        value(name, *data);
    }
}

/// @brief Unknown attributes and duplicate spellings are rejected rather than silently discarded.
bool fields::finish() const
{
    if (!valid_ || !node_)
    {
        return false;
    }

    if (!reading_)
    {
        return true;
    }

    std::set<std::string_view> seen;
    for (const auto attr : node_.attributes())
    {
        if (!known_.contains(attr.name()) || !seen.insert(attr.name()).second)
        {
            return false;
        }
    }

    return true;
}

/// @brief Whitespace is skipped by parsing; other non-comment children are rejected.
bool empty(pugi::xml_node node)
{
    for (const auto child : node.children())
    {
        if (child.type() != pugi::node_comment)
        {
            return false;
        }
    }

    return true;
}

/// @brief Admit only bounded, valid text.
bool validate_draft_text(std::string_view text, std::size_t limit)
{
    return text.size() <= limit && mvvm::validate_text(text, limit);
}

/// @brief Preserve an explicit byte-budget failure across serializer callbacks.
void writer::write(const void* chunk, std::size_t size)
{
    if (!valid || size > max_bytes - bytes.size())
    {
        valid = false;
        return;
    }

    bytes.append(static_cast<const char*>(chunk), size);
}

/// @brief No text-to-number, integer-to-double or truthy-value coercion crosses the schema.
void scalar_fields(fields& codec, mvvm::value& value)
{
    auto type = static_cast<unsigned>(mvvm::type_of(value));
    codec.value("type", type);
    if (type > 3)
    {
        codec.reject();
        return;
    }

    if (codec.reading())
    {
        switch (static_cast<mvvm::value_type>(type))
        {
            case mvvm::value_type::boolean:
                value = false;
                break;
            case mvvm::value_type::integer:
                value = std::int64_t{0};
                break;
            case mvvm::value_type::number:
                value = 0.0;
                break;
            case mvvm::value_type::text:
                value = std::string{};
                break;
        }
    }

    std::visit(
        [&](auto& item)
        {
            codec.value("value", item);
        },
        value);
}

/// @brief Numeric kinds are versioned authoring vocabulary, distinct from runtime asset kinds.
void reference_fields(fields& codec, item_ref& item)
{
    auto kind = static_cast<unsigned>(item.kind);
    codec.value("kind", kind);
    if (kind > static_cast<unsigned>(item_kind::transition))
    {
        codec.reject();
        return;
    }

    item.kind = static_cast<item_kind>(kind);
    codec.value("id", item.id);
}
} // namespace atlas::editor_flow::detail
