/** @file @brief Allocator-retaining immutable item storage shared by captured views. */
#pragma once
#include <algorithm>
#include <atlas/mvvm/collection.hpp>
#include <stdexcept>

namespace atlas::mvvm::detail
{
/// @brief Snapshot retains its resource until all vectors have been destroyed.
struct collection_data
{
    std::shared_ptr<std::pmr::memory_resource> memory; ///< Declared before all PMR containers.
    schema description;                 ///< Immutable layout, safe beyond model destruction.
    collection_handle slot;             ///< Checked collection layout.
    std::pmr::vector<item_handle> rows; ///< Ordered identities.
    std::pmr::vector<value> values;     ///< Flat declaration-order item fields.
    std::pmr::vector<std::pair<std::uint64_t, std::size_t>> index; ///< Sorted key lookup.

    collection_data(std::shared_ptr<std::pmr::memory_resource> resource, const schema& layout,
                    collection_handle collection)
        : memory(std::move(resource)), description(layout), slot(collection), rows(0, memory.get()),
          values(0, memory.get()), index(0, memory.get())
    {
    } ///< Retain resource before creating its containers.

    void reindex()
    {
        index.clear();
        index.reserve(rows.size());
        for (std::size_t i = 0; i < rows.size(); ++i)
        {
            index.emplace_back(rows[i].key, i);
        }

        std::sort(index.begin(), index.end());
    } ///< Rebuild only before immutable publication.
};

void apply_collection_edit(collection_data& data, const collection_edit& edit,
                           std::uint64_t instance, std::uint64_t& sequence,
                           std::pmr::vector<collection_change>& changes,
                           const schema_limits& limits); ///< Apply only to a private candidate.
} // namespace atlas::mvvm::detail
