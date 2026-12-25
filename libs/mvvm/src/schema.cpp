/** @file @brief Compile editor/generated definitions into immutable typed slot metadata. */
#include "schema_state.hpp"
#include <algorithm>

namespace atlas::mvvm
{
namespace
{
/// @brief Binary search is used only while resolving authoring names to runtime slots.
std::optional<std::uint32_t>
find_slot(const std::vector<std::pair<std::string, std::uint32_t>>& index,
          std::string_view name) noexcept
{
    const auto it = std::lower_bound(index.begin(), index.end(), name,
                                     [](const auto& item, auto key)
                                     {
                                         return item.first < key;
                                     });
    if (it == index.end() || it->first != name)
    {
        return std::nullopt;
    }

    return it->second;
}

} // namespace

/// @brief A schema copy shares immutable metadata and process-local slot identity.
schema::schema(std::shared_ptr<const detail::schema_data> data) : data_(std::move(data))
{
}

/// @brief Literal factories retain a non-publishable identity if their definition is invalid.
schema compile(const definition& source, schema_limits limits,
               const diagnostics::services& destinations)
{
    const auto compiled = try_compile(source, limits, destinations);
    if (const auto* value = compiled.value_if())
    {
        return *value;
    }

    return schema{std::make_shared<const detail::schema_data>()};
}

/// @brief Resolve a collection or return the reserved invalid identity.
collection_handle schema::collection(std::string_view name) const
{
    const auto slot = find_slot(data_->collections, name);
    if (!slot)
    {
        return {};
    }

    return {data_->id, *slot};
}

/// @brief Borrow a collection only after validating schema and bounds.
const collection_definition* schema::describe(collection_handle slot) const
{
    if (slot.schema != data_->id || slot.index >= data_->source.collections.size())
    {
        return nullptr;
    }

    return &data_->source.collections[slot.index];
}

/// @brief Validate both the collection and the field before exposing an item slot.
item_field_handle schema::item_field(collection_handle slot, std::string_view name) const
{
    if (!describe(slot))
    {
        return {};
    }

    const auto index = find_slot(data_->item_fields[slot.index], name);
    if (!index)
    {
        return {};
    }

    return {slot, *index};
}

/// @brief Check layout generation before indexing an item field.
std::optional<value_type> schema::item_type(item_field_handle slot) const
{
    const auto* layout = describe(slot.collection);
    if (!layout || slot.index >= layout->fields.size())
    {
        return std::nullopt;
    }

    return type_of(layout->fields[slot.index].initial);
}

/// @brief Resolve an optional field in the scalar namespace.
std::optional<field_handle> schema::find_field(std::string_view name) const noexcept
{
    if (const auto slot = find_slot(data_->fields, name))
    {
        return field_handle{data_->id, *slot};
    }

    return std::nullopt;
}

/// @brief Repeated reads use the resolved handle rather than repeating this lookup.
field_handle schema::field(std::string_view name) const
{
    return find_field(name).value_or(field_handle{});
}

/// @brief Actions and events have distinct namespaces and handle types.
action_handle schema::action(std::string_view name) const
{
    const auto slot = find_slot(data_->actions, name);
    if (!slot)
    {
        return {};
    }

    return {data_->id, *slot};
}

/// @brief Resolve an authored output event once during wiring.
event_handle schema::event(std::string_view name) const
{
    const auto slot = find_slot(data_->events, name);
    if (!slot)
    {
        return {};
    }

    return {data_->id, *slot};
}

/// @brief Forged indexes cannot escape schema identity/range validation.
std::optional<value_type> schema::type(field_handle slot) const
{
    if (slot.schema != data_->id || slot.index >= data_->source.fields.size())
    {
        return std::nullopt;
    }

    return type_of(data_->source.fields[slot.index].initial);
}

/// @brief Definition storage remains alive with this immutable schema.
const definition& schema::describe() const noexcept
{
    return data_->source;
}

/// @brief Runtime identity is intentionally independent of persistent asset identity.
std::uint64_t schema::identity() const noexcept
{
    return data_->id;
}
} // namespace atlas::mvvm
