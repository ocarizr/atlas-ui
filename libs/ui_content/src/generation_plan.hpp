/** @file @brief Private all-host candidate transport and isolated subtree staging. */
#pragma once
#include "generation_state.hpp"

namespace atlas::ui_content::detail
{
/// @brief One host candidate owns replacement transport without changing the live host.
struct generation_candidate
{
    std::size_t id;               ///< Session-local host index.
    bool rejected{};              ///< No staged work can be published after an admission failure.
    generation_host& host;        ///< Destination after all staging succeeds.
    mvvm::collection_view source; ///< Complete next collection capture.
    std::pmr::vector<std::shared_ptr<detail::generation_entry>>
        entries;                                   ///< Retained or fresh cells.
    std::pmr::vector<entry_ticket> tickets;        ///< Contiguous next observation.
    std::pmr::vector<mvvm::item_handle> selection; ///< Removed generations filtered before commit.
    std::size_t logical = 0; ///< Complete next logical capacity, independent from realization.
    std::shared_ptr<const ui::item_source> geometry{}; ///< Candidate or retained exact extents.
    ui::virtual_range range{};    ///< Admitted logical cells, including overscan.
    float offset = 0;             ///< Candidate clamped/rebased logical scroll position.
    ui::element_handle content{}; ///< Future published geometry canvas.
    std::optional<mvvm::item_handle> focused{}; ///< Candidate full logical focus.
    std::size_t focus_index = 0; ///< Candidate ordinal for removal fallback and keyboard movement.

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
/// @brief Prepare bounded realization and authoritative extents without editing the live tree.
bool prepare_generation_window(generation_candidate& candidate, const ui::element_tree& tree,
                               const generation_limits& limits,
                               const std::shared_ptr<std::pmr::memory_resource>& memory);
/// @brief Admit one viewport navigation binding and exact geometry inside the shared transaction.
ui::element_handle stage_generation_canvas(generation_candidate& candidate,
                                           ui::subtree_transaction& edit);
/// @brief Create or move the clipped outer box without changing widget-local layout policy.
ui::element_handle stage_generation_cell(generation_candidate& candidate,
                                         ui::subtree_transaction& edit, std::size_t index,
                                         const std::shared_ptr<generation_entry>& retained);
/// @brief Publish prepared geometry and logical focus with no allocations or callbacks.
void commit_generation_window(generation_candidate& candidate);
/// @brief Stage one host and return an optional focus fallback without changing live state.
std::optional<ui::element_handle>
stage_generation(generation_candidate& candidate, ui::subtree_transaction& edit,
                 const generation_limits& limits, std::uint64_t session, std::uint64_t& serial,
                 std::span<const ui::element_handle> focused_ancestors);
} // namespace atlas::ui_content::detail
