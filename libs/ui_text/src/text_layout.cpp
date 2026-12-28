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
    if (request.fallback.empty() || request.fallback.size() > 256 ||
        request.fallback.find('\0') != request.fallback.npos || request.weight < 1 ||
        request.weight > 999 || request.alignment > ui::paragraph_alignment::end ||
        request.font_bytes.size() > std::size_t{16} * 1024 * 1024 ||
        (request.caret && *request.caret > request.text.size()) ||
        request.selection_start > request.text.size() ||
        request.selection_size > request.text.size() - request.selection_start ||
        request.text.size() > 16384 || request.family.empty() || request.family.size() > 256 ||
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
        text_layout empty;
        if (request.caret)
        {
            empty.caret = ui::layout_rect{
                request.alignment == ui::paragraph_alignment::end      ? request.width - 1
                : request.alignment == ui::paragraph_alignment::center ? request.width / 2
                                                                       : 0,
                0, 1, request.size};
        }

        return shaped_text::success(std::move(empty));
    }

    auto shaped = detail::shape_native(request);
    if (!shaped.has_value())
    {
        scope.fail();
    }

    return shaped;
}

/// @brief Place the caret only over real text, never inside a hint.
shaped_text shape_text_box(const ui::text_box& field, float width, float dpi, bool focused)
{
    const auto& options = field.options();
    const auto& style = options.style;
    text_request request{.text = field.display(),
                         .family = style.family,
                         .size = style.size,
                         .width = width,
                         .dpi = dpi,
                         .wrap = options.wrap,
                         .fallback = style.fallback,
                         .weight = style.weight,
                         .italic = style.italic,
                         .underline = style.underline,
                         .strike = style.strike,
                         .alignment = style.alignment,
                         .font_bytes = field.font()};
    if (focused)
    {
        const auto& entry = field.entry();
        request.caret = entry.caret();
        if (!entry.selection().empty())
        {
            request.selection_start =
                static_cast<std::size_t>(entry.selection().data() - entry.value().data());
            request.selection_size = entry.selection().size();
        }
    }

    return shape(request);
}
} // namespace atlas::ui_text
