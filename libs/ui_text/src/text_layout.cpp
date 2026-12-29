/** @file @brief Bounded public entry point for text layout and grayscale coverage. */
#include "layout_backend.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <cmath>

namespace atlas::ui_text
{
/// @brief Query whether the build contains a supported backend.
bool available() noexcept
{
    return detail::backend_available();
}

namespace
{
/// @brief Validate work limits before entering the native font service.
shaped_text shape_line(const text_request& request, const diagnostics::services& sinks,
                       std::span<const ui::text_run> runs) noexcept
{
    diagnostics::operation_measurement scope{sinks, {"ui.text.shape", "ui.text.cpu"}};
    const auto bounded = [](float value, float low, float high)
    {
        return std::isfinite(value) && value >= low && value <= high;
    };
    if (!std::ranges::all_of(request.color,
                             [](float value)
                             {
                                 return value >= 0 && value <= 1;
                             }) ||
        request.fallback.empty() || request.fallback.size() > 256 ||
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

    auto shaped = detail::shape_native(request, runs);
    if (!shaped.has_value())
    {
        scope.fail();
    }

    return shaped;
}

/// @brief Translate paragraph-local geometry without changing native visual order.
bool append_paragraph(text_layout& output, text_layout& part, float gap, std::size_t& bytes)
{
    const auto top = output.size.height;
    for (auto glyph : part.glyphs)
    {
        glyph.bitmap += output.bitmaps.size();
        glyph.bounds.y += top;
        output.glyphs.push_back(glyph);
    }

    for (auto& bitmap : part.bitmaps)
    {
        bytes += bitmap.coverage.size();
        if (bytes > std::size_t{16} * 1024 * 1024)
        {
            return false;
        }

        output.bitmaps.push_back(std::move(bitmap));
    }

    for (auto rect : part.selection)
    {
        rect.y += top;
        output.selection.push_back(rect);
    }

    if (part.caret)
    {
        output.caret = part.caret;
        output.caret->y += top;
    }

    output.size.width = std::max(output.size.width, part.size.width);
    output.size.height += part.size.height + gap;
    output.lines += part.lines;
    output.faces += part.faces;
    output.missing_glyphs += part.missing_glyphs;
    output.family_substituted |= part.family_substituted;
    return true;
}

/// @brief DirectWrite alignment applies to a whole layout, so split only at hard breaks.
shaped_text shape_rich(const text_request& request, const ui::rich_text& rich,
                       const ui::text_box_style& base)
{
    text_layout output;
    std::size_t bytes = 0, index = 0, first_run = 0;
    const auto text = request.text;
    for (std::size_t start = 0;;)
    {
        const auto end = std::min(text.size(), text.find('\n', start));
        const auto paragraph = rich.paragraphs.empty() ? ui::paragraph_style{base.alignment, 0}
                                                       : rich.paragraphs[index++];
        auto part = request;
        part.text = text.substr(start, end - start);
        part.alignment = paragraph.alignment;
        if (request.caret && *request.caret >= start && *request.caret <= end)
        {
            part.caret = *request.caret - start;
        }
        else
        {
            part.caret.reset();
        }

        const auto left = std::clamp(request.selection_start, start, end);
        const auto right = std::clamp(request.selection_start + request.selection_size, start, end);
        part.selection_start = left - start;
        part.selection_size = right - left;
        std::vector<ui::text_run> runs;
        while (first_run < rich.runs.size() &&
               rich.runs[first_run].start + rich.runs[first_run].length <= start)
        {
            ++first_run;
        }

        for (auto i = first_run; i < rich.runs.size() && rich.runs[i].start < end; ++i)
        {
            const auto& run = rich.runs[i];
            const auto begin = std::max<std::size_t>(start, run.start);
            const auto limit = std::min<std::size_t>(end, run.start + run.length);
            if (limit > begin)
            {
                runs.push_back({static_cast<std::uint32_t>(begin - start),
                                static_cast<std::uint32_t>(limit - begin), run.style});
            }
        }

        const bool selected_break = end < text.size() && request.selection_start <= end &&
                                    request.selection_start + request.selection_size > end;
        const auto caret = part.caret;
        if (selected_break)
        {
            part.caret = part.text.size();
        }

        auto result = shape_line(part, {}, runs);
        if (!result.has_value())
        {
            return result;
        }

        auto& layout = *result.value_if();
        if (part.text.empty())
        {
            layout.lines = 1;
            layout.size.height = base.size;
        }

        if (selected_break && layout.caret)
        {
            layout.selection.push_back(*layout.caret);
            if (!caret)
            {
                layout.caret.reset();
            }
            else if (*caret != part.text.size())
            {
                part.caret = caret;
                auto actual = shape_line(part, {}, runs);
                if (!actual.has_value())
                {
                    return actual;
                }

                layout.caret = actual.value_if()->caret;
            }
        }

        if (!append_paragraph(output, layout, end == text.size() ? 0 : paragraph.spacing, bytes))
        {
            return shaped_text::failure(text_error{text_errc::glyph_limit, "combine paragraphs"});
        }

        if (end == text.size())
        {
            break;
        }

        start = end + 1;
    }

    return shaped_text::success(std::move(output));
}
} // namespace

/// @brief Shape an ordinary unformatted label.
shaped_text shape(const text_request& request, const diagnostics::services& sinks) noexcept
{
    return shape_line(request, sinks, {});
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
        const auto& entry = field.display_entry();
        request.caret = entry.caret();
        if (!entry.selection().empty())
        {
            request.selection_start =
                static_cast<std::size_t>(entry.selection().data() - entry.value().data());
            request.selection_size = entry.selection().size();
        }
    }

    if (const auto& rich = field.display_formatting())
    {
        request.color = style.color;
        if (!field.display_entry().value().empty())
        {
            return shape_rich(request, *rich, style);
        }

        if (!rich->paragraphs.empty())
        {
            request.alignment = rich->paragraphs.front().alignment;
        }
    }

    return shape(request);
}
} // namespace atlas::ui_text
