/** @file @brief Exact geometry and logical focus outlive bounded physical entry realizations. */
#pragma once
#include <atlas/ui/virtual_range.hpp>
#include <atlas/ui_content/item_generation.hpp>

namespace atlas::ui_content::detail
{
/// @brief Owner-only weak handlers use immutable captures, never mutable model callbacks.
struct generation_navigation
{
    std::optional<mvvm::collection_view> source{}; ///< Last completely published source capture.
    std::optional<mvvm::item_handle> focused{};    ///< Full insertion identity, even offscreen.
    std::optional<mvvm::item_handle> pending{}; ///< Explicit logical reveal at the next boundary.
    std::size_t index = 0; ///< Last published focused ordinal, used for removal fallback.
    std::size_t pending_index =
        0;                     ///< Queued ordinal supports several navigation packets per frame.
    std::size_t available = 0; ///< Present cells before fixed-capacity exclusion.
    std::string descendant{};  ///< Bounded template-local focus bookmark.
    ui::scroll_navigation_actions actions{}; ///< Device-independent navigation IDs.
    bool active = true;                      ///< Retired controllers make retained handlers inert.
    bool restoring = false;                  ///< Proxy focus transitions preserve logical identity.
    bool restore_empty = false; ///< One-shot viewport fallback after the last focused item retires.
};

/// @brief Geometry metadata is O(logical count); retained UI state is O(realized count).
struct generation_virtual_state
{
    std::shared_ptr<const ui::item_source> geometry{}; ///< Geometry indices are not model item IDs.
    std::optional<mvvm::item_field_handle> height_field{}; ///< Resolved once during registration.
    std::shared_ptr<generation_navigation> navigation =
        std::make_shared<generation_navigation>(); ///< Retained through input cleanup.
    ui::element_handle content{}; ///< One owned canvas covering the complete logical extent.
    float requested_height = 0;   ///< Pending inside-padding viewport measurement.
    float height = 0;             ///< Last successful measured viewport height.
};

/// @brief Validate the extent contract before subscribing or invoking a widget factory.
std::shared_ptr<generation_virtual_state>
make_generation_virtual(const mvvm::schema& schema, mvvm::collection_handle collection,
                        const generation_policy& policy, const generation_limits& limits);
/// @brief Shared full-identity lookup; ordinal keys from geometry never enter model bindings.
std::optional<std::size_t> generation_position(const mvvm::collection_view& source,
                                               mvvm::item_handle item, std::size_t count);
/// @brief Capture navigation before ordinary physical-neighbor input can target overscan rows.
std::shared_ptr<ui::input_handler>
generation_navigation_handler(std::shared_ptr<generation_navigation> state);
} // namespace atlas::ui_content::detail
