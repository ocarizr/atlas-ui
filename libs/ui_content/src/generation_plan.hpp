/** @file @brief Private all-host candidate transport and isolated subtree staging. */
#pragma once
#include "generation_state.hpp"

namespace atlas::ui_content::detail
{
/// @brief One host candidate owns replacement transport without changing the live host.
struct generation_candidate
{
    std::size_t id;               ///< Session-local host index.
    generation_host& host;        ///< Destination after all staging succeeds.
    mvvm::collection_view source; ///< Complete next collection capture.
    std::pmr::vector<std::shared_ptr<detail::generation_entry>>
        entries;                                   ///< Retained or fresh cells.
    std::pmr::vector<entry_ticket> tickets;        ///< Contiguous next observation.
    std::pmr::vector<mvvm::item_handle> selection; ///< Removed generations filtered before commit.

    generation_candidate(generation_host& value, std::size_t index,
                         std::pmr::memory_resource* memory)
        : id(index), host(value), source(value.model ? value.model->capture(value.collection)
                                                     : value.pending.value_or(value.source)),
          entries(0, memory), tickets(0, memory), selection(0, memory)
    {
    } ///< Own one candidate capture.
};

/// @brief Resolve exact logical count independently of geometric host policy.
std::size_t generation_count(const generation_host& host, const mvvm::collection_view& source);
/// @brief Stage one host and return an optional focus fallback without changing live state.
std::optional<ui::element_handle>
stage_generation(generation_candidate& candidate, ui::subtree_transaction& edit,
                 const generation_limits& limits, std::uint64_t session, std::uint64_t& serial,
                 std::span<const ui::element_handle> focused_ancestors);
} // namespace atlas::ui_content::detail
