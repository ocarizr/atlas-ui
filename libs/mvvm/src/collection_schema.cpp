/** @file @brief Validate bounded collection defaults before immutable schema publication. */
#include "schema_state.hpp"
#include <algorithm>

namespace atlas::mvvm::detail
{
/// @brief All records match the declared types and use nonzero unique keys.
void validate_collection(const collection_definition& source, schema_limits limits)
{
    if (source.items.size() > limits.max_collection_items ||
        (!source.fields.empty() &&
         source.items.size() > limits.max_collection_values / source.fields.size()))
    {
        throw std::overflow_error("MVVM collection item/value limit exhausted");
    }

    for (const auto& field : source.fields)
    {
        validate_value(field.initial, limits.max_text_bytes);
    }

    std::vector<std::uint64_t> keys;
    keys.reserve(source.items.size());
    for (const auto& item : source.items)
    {
        if (!item.key || item.fields.size() != source.fields.size())
        {
            throw std::invalid_argument("invalid MVVM item key or field count");
        }

        keys.push_back(item.key);
        for (std::size_t i = 0; i < item.fields.size(); ++i)
        {
            if (type_of(item.fields[i]) != type_of(source.fields[i].initial))
            {
                throw std::invalid_argument("MVVM item field type mismatch");
            }

            validate_value(item.fields[i], limits.max_text_bytes);
        }
    }

    std::sort(keys.begin(), keys.end());
    if (std::adjacent_find(keys.begin(), keys.end()) != keys.end())
    {
        throw std::invalid_argument("duplicate MVVM item key");
    }
}
} // namespace atlas::mvvm::detail
