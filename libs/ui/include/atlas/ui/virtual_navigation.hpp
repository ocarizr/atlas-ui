/**
 * @file
 * @brief Logical navigation shared by virtual lists and generated entries.
 */
#pragma once
#include <atlas/ui/input_session.hpp>

namespace atlas::ui
{
/// @brief Requests in logical item order, independent of the realized window.
enum class virtual_direction : std::uint8_t
{
    none,     ///< Leave logical focus unchanged.
    previous, ///< Move toward the preceding item.
    next,     ///< Move toward the following item.
    first,    ///< Jump to the beginning.
    last      ///< Jump to the end.
};

/// @brief Translate a vertical key press or performed nonzero action without consulting focus.
[[nodiscard]] virtual_direction
resolve_virtual_direction(const routed_event& event,
                          const scroll_navigation_actions& actions) noexcept;
} // namespace atlas::ui
