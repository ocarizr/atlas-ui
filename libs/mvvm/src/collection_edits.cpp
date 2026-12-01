/** @file @brief Explicit collection edit constructors avoid partially initialized commands. */
#include <atlas/mvvm/collection.hpp>

namespace atlas::mvvm
{
/// @brief Own a complete record for a validated insertion position.
collection_edit collection_edit::insert(std::size_t position, item_record record)
{
    return {collection_change_kind::inserted, {}, position, {}, std::move(record)};
}

/// @brief Address one insertion generation for removal.
collection_edit collection_edit::remove(item_handle item)
{
    return {collection_change_kind::removed, item};
}

/// @brief Preserve item identity while selecting a final ordered position.
collection_edit collection_edit::move(item_handle item, std::size_t position)
{
    return {collection_change_kind::moved, item, position};
}

/// @brief Own replacement values without changing key or insertion generation.
collection_edit collection_edit::replace(item_handle item, std::vector<value> fields)
{
    return {collection_change_kind::replaced, item, 0, {}, {item.key, std::move(fields)}};
}

/// @brief Own one strictly typed field write for a specific item.
collection_edit collection_edit::set(item_handle item, item_field_handle field, value data)
{
    return {collection_change_kind::field_changed, item, 0, field, {item.key, {std::move(data)}}};
}
} // namespace atlas::mvvm
