/**
 * @file
 * @brief Immutable calculated geometry tied to one tree layout-input revision.
 */
#pragma once
#include <atlas/ui/layout_types.hpp>
#include <atlas/ui/phase_results.hpp>
#include <atlas/ui/scrollbar.hpp>
#include <optional>

namespace atlas::ui
{
namespace detail
{
class layout_snapshot_data; ///< Private allocator-retaining output storage.
}

/// @brief Owned result; other threads require synchronized publication before const reads.
class layout_snapshot
{
  public:
    layout_snapshot() = default; ///< Empty session/revision-zero result.

    [[nodiscard]] frame_status status() const noexcept
    {
        return status_;
    } ///< A failed calculation never exposes a partial forest.

    std::uint64_t session() const noexcept;                ///< Captured tree identity.
    std::uint64_t revision() const noexcept;               ///< Captured geometry-input revision.
    layout_rect viewport() const noexcept;                 ///< Captured logical viewport.
    std::span<const layout_item> items() const noexcept;   ///< Ascending live slot order.
    std::span<const scroll_item> scrolls() const noexcept; ///< Sparse scroll-owner metadata.
    std::optional<scroll_geometry>
    find_scroll(element_handle target) const; ///< Reject stale, foreign or non-scroll identities.
    std::span<const scrollbar_item> scrollbars() const noexcept; ///< Sparse derived track/thumbs.
    std::optional<scrollbar_geometry>
    find_scrollbar(element_handle target) const; ///< Exact chrome identity.
    std::optional<layout_geometry>
    find(element_handle target) const; ///< Reject stale/foreign identities.
  private:
    frame_status status_;       ///< Checked preflight and worker outcome.
    friend class layout_engine; ///< Only completed calculation publishes storage.
    explicit layout_snapshot(
        std::shared_ptr<const detail::layout_snapshot_data> data); ///< Retain output.
    std::shared_ptr<const detail::layout_snapshot_data> data_;     ///< Shared immutable values.
};
} // namespace atlas::ui
