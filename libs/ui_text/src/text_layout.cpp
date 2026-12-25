/** @file @brief Bounded public entry point for text layout and grayscale coverage. */
#include "layout_backend.hpp"
#include <atlas/diagnostics/services.hpp>
#include <cmath>

namespace atlas::ui_text
{
/// @brief Query whether the build contains a supported backend.
bool available() noexcept
{
    return detail::backend_available();
}

/// @brief Validate work limits before entering the native font service.
shaped_text shape(const text_request& request, const diagnostics::services& sinks) noexcept
{
    diagnostics::operation_measurement scope{sinks, {"ui.text.shape", "ui.text.cpu"}};
    const auto bounded = [](float value, float low, float high)
    {
        return std::isfinite(value) && value >= low && value <= high;
    };
    if (request.text.size() > 16384 || request.family.empty() || request.family.size() > 256 ||
        request.locale.empty() || request.locale.size() > 85 ||
        request.text.find('\0') != request.text.npos ||
        request.family.find('\0') != request.family.npos ||
        request.locale.find('\0') != request.locale.npos || !bounded(request.size, 1, 256) ||
        !bounded(request.width, 1, 32768) || !bounded(request.dpi, 48, 768))
    {
        scope.fail();
        return shaped_text::failure(text_error{text_errc::request, "validate text request"});
    }

    if (request.text.empty())
    {
        return shaped_text::success(text_layout{});
    }

    auto shaped = detail::shape_native(request);
    if (!shaped.has_value())
    {
        scope.fail();
    }

    return shaped;
}
} // namespace atlas::ui_text
