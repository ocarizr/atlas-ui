/** @file @brief Compile editor/generated definitions into immutable typed slot metadata. */
#include "schema_state.hpp"
#include <algorithm>

namespace atlas::mvvm
{
namespace
{
/// @brief Preserve name and protocol diagnostics for the existing runtime.
void reject_signature(schema_errc code)
{
    if (code == schema_errc::duplicate_name)
    {
        throw std::invalid_argument("duplicate MVVM name");
    }

    if (code == schema_errc::signal_limit)
    {
        throw std::overflow_error("MVVM signal limit exhausted");
    }

    if (code == schema_errc::parameter_limit)
    {
        throw std::overflow_error("MVVM parameter limit exhausted");
    }

    if (code == schema_errc::parameter_type)
    {
        throw std::invalid_argument("invalid MVVM parameter type");
    }
}

/// @brief Binary search is used only while resolving authoring names to runtime slots.
std::uint32_t lookup(const std::vector<std::pair<std::string, std::uint32_t>>& index,
                     std::string_view name)
{
    const auto it = std::lower_bound(index.begin(), index.end(), name,
                                     [](const auto& item, auto key)
                                     {
                                         return item.first < key;
                                     });
    if (it == index.end() || it->first != name)
    {
        throw std::invalid_argument("unknown MVVM name: " + std::string{name});
    }

    return it->second;
}
} // namespace

/// @brief A schema copy shares immutable metadata and process-local slot identity.
schema::schema(std::shared_ptr<const detail::schema_data> data) : data_(std::move(data))
{
}

/// @brief Retain runtime callers' exception categories during checked API migration.
schema compile(const definition& source, schema_limits limits,
               const diagnostics::services& destinations)
{
    const auto compiled = try_compile(source, limits, destinations);
    if (const auto* value = compiled.value_if())
    {
        return *value;
    }

    compiled.error_if()->raise();
}

/// @brief Existing runtime and authored XML callers share semantic diagnostics.
[[noreturn]] void schema_error::raise() const
{
    reject_signature(code);
    if (code == schema_errc::limits)
    {
        throw std::invalid_argument("invalid MVVM schema limits");
    }

    if (code == schema_errc::field_limit)
    {
        throw std::overflow_error("MVVM field limit exhausted");
    }

    if (code == schema_errc::collection_limit)
    {
        throw std::overflow_error("MVVM collection limit exhausted");
    }

    if (code == schema_errc::item_field_limit)
    {
        throw std::overflow_error("MVVM item field limit exhausted");
    }

    if (code == schema_errc::item_limit || code == schema_errc::item_shape ||
        code == schema_errc::item_type || code == schema_errc::duplicate_key)
    {
        detail::reject_collection(code);
    }

    detail::reject_value(code);
}

/// @brief Resolve collection names only at setup.
collection_handle schema::collection(std::string_view name) const
{
    return {data_->id, lookup(data_->collections, name)};
}

/// @brief Reject foreign schemas before indexing collection metadata.
const collection_definition& schema::describe(collection_handle slot) const
{
    if (slot.schema != data_->id || slot.index >= data_->source.collections.size())
    {
        throw std::invalid_argument("foreign or invalid MVVM collection slot");
    }

    return data_->source.collections[slot.index];
}

/// @brief Resolve an item field in its independent collection layout.
item_field_handle schema::item_field(collection_handle slot, std::string_view name) const
{
    (void)describe(slot);
    return {slot, lookup(data_->item_fields[slot.index], name)};
}

/// @brief Item fields never alias scalar slots or another collection.
value_type schema::item_type(item_field_handle slot) const
{
    const auto& fields = describe(slot.collection).fields;
    if (slot.index >= fields.size())
    {
        throw std::invalid_argument("invalid MVVM item field slot");
    }

    return type_of(fields[slot.index].initial);
}

/// @brief Repeated reads use the resolved handle rather than repeating this lookup.
field_handle schema::field(std::string_view name) const
{
    return {data_->id, lookup(data_->fields, name)};
}

/// @brief Actions and events have distinct namespaces and handle types.
action_handle schema::action(std::string_view name) const
{
    return {data_->id, lookup(data_->actions, name)};
}

/// @brief Resolve an authored output event once during wiring.
event_handle schema::event(std::string_view name) const
{
    return {data_->id, lookup(data_->events, name)};
}

/// @brief Forged indexes cannot escape schema identity/range validation.
value_type schema::type(field_handle slot) const
{
    if (slot.schema != data_->id || slot.index >= data_->source.fields.size())
    {
        throw std::invalid_argument("foreign or invalid MVVM field slot");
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
