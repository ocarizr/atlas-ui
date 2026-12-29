/** @file @brief SDK-disabled build retains portable atlas operations and reports unavailable
 * shaping. */
#include "layout_backend.hpp"

namespace atlas::ui_text::detail
{
/// @brief This build has no platform text shaping service.
bool backend_available() noexcept
{
    return false;
}

/// @brief Fail explicitly for a nonempty request requiring native shaping.
shaped_text shape_native(const text_request&, std::span<const ui::text_run>) noexcept
{
    return shaped_text::failure(text_error{text_errc::unavailable, "select text backend"});
}
} // namespace atlas::ui_text::detail
