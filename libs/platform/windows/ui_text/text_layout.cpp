/** @file @brief DirectWrite shaping and logical layout over installed system fonts. */
#include "../../../ui_text/src/layout_backend.hpp"
#include "glyph_capture.hpp"

#include <string>

namespace atlas::ui_text::detail
{
namespace
{
using Microsoft::WRL::ComPtr;

/// @brief Convert exact UTF-8, rejecting invalid input before passing it to the layout engine.
std::optional<std::wstring> utf16(std::string_view input) noexcept
{
    const auto needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(),
                                            static_cast<int>(input.size()), nullptr, 0);
    if (needed <= 0)
    {
        return std::nullopt;
    }

    std::wstring result(static_cast<std::size_t>(needed), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(),
                            static_cast<int>(input.size()), result.data(), needed) != needed)
    {
        return std::nullopt;
    }

    return result;
}

/// @brief Ask for the shared factory on each call so a failed startup can be retried.
std::optional<text_error> factory(ComPtr<IDWriteFactory4>& value) noexcept
{
    return check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory4),
                                     reinterpret_cast<IUnknown**>(value.GetAddressOf())),
                 "create DirectWrite factory");
}

/// @brief Replace an unavailable requested family with the tool UI's default family.
std::optional<text_error> font_family(IDWriteFactory4& source, std::wstring& name,
                                      text_layout& output) noexcept
{
    ComPtr<IDWriteFontCollection> fonts;
    if (const auto error =
            check(source.GetSystemFontCollection(fonts.GetAddressOf()), "load system fonts"))
    {
        return error;
    }

    UINT32 index = 0;
    BOOL exists = FALSE;
    if (const auto error =
            check(fonts->FindFamilyName(name.c_str(), &index, &exists), "find requested family"))
    {
        return error;
    }

    if (!exists)
    {
        output.family_substituted = true;
        name = L"Segoe UI";
    }

    return std::nullopt;
}

/// @brief Configure a native ellipsis only for explicitly trimmed labels.
std::optional<text_error> apply_ellipsis(IDWriteFactory4& source, IDWriteTextFormat& format,
                                         IDWriteTextLayout& layout) noexcept
{
    const DWRITE_TRIMMING options{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    ComPtr<IDWriteInlineObject> sign;
    if (const auto error = check(source.CreateEllipsisTrimmingSign(&format, sign.GetAddressOf()),
                                 "create ellipsis"))
    {
        return error;
    }

    return check(layout.SetTrimming(&options, sign.Get()), "trim UI text");
}
} // namespace

/// @brief The selected Windows build supports native shaping.
bool backend_available() noexcept
{
    return true;
}

/// @brief DirectWrite chooses runs, fallback, wrapping and base-direction positioning.
shaped_text shape_native(const text_request& request) noexcept
{
    const auto text = utf16(request.text);
    const auto locale = utf16(request.locale);
    auto family = utf16(request.family);
    if (!text || !locale || !family)
    {
        return shaped_text::failure(text_error{text_errc::encoding, "convert UTF-8 text"});
    }

    ComPtr<IDWriteFactory4> shared;
    if (const auto error = factory(shared))
    {
        return shaped_text::failure(*error);
    }

    auto& source = *shared.Get();
    text_layout result;
    if (const auto error = font_family(source, *family, result))
    {
        return shaped_text::failure(*error);
    }

    ComPtr<IDWriteTextFormat> format;
    if (const auto error =
            check(source.CreateTextFormat(family->c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                          DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                          request.size, locale->c_str(), format.GetAddressOf()),
                  "create text format"))
    {
        return shaped_text::failure(*error);
    }

    if (const auto error =
            check(format->SetWordWrapping(request.wrap ? DWRITE_WORD_WRAPPING_WRAP
                                                       : DWRITE_WORD_WRAPPING_NO_WRAP),
                  "set text wrapping"))
    {
        return shaped_text::failure(*error);
    }

    if (request.right_to_left)
    {
        if (const auto error =
                check(format->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT),
                      "set paragraph direction"))
        {
            return shaped_text::failure(*error);
        }
    }

    ComPtr<IDWriteTextLayout> layout;
    if (const auto error = check(
            source.CreateTextLayout(text->data(), static_cast<UINT32>(text->size()), format.Get(),
                                    request.width, 32768.f, layout.GetAddressOf()),
            "shape UI text"))
    {
        return shaped_text::failure(*error);
    }

    if (request.ellipsis)
    {
        if (const auto error = apply_ellipsis(source, *format.Get(), *layout.Get()))
        {
            return shaped_text::failure(*error);
        }
    }

    DWRITE_TEXT_METRICS metrics{};
    if (const auto error = check(layout->GetMetrics(&metrics), "measure UI text"))
    {
        return shaped_text::failure(*error);
    }

    result.size = {metrics.widthIncludingTrailingWhitespace, metrics.height};
    result.lines = metrics.lineCount;
    const auto capture = Microsoft::WRL::Make<glyph_capture>(source, request.dpi / 96.f, result);
    if (!capture)
    {
        return shaped_text::failure(text_error{text_errc::storage, "create glyph capture"});
    }

    const auto drawn = layout->Draw(nullptr, capture.Get(), 0, 0);
    if (const auto error = capture->failure())
    {
        return shaped_text::failure(*error);
    }

    if (const auto error = check(drawn, "capture shaped glyphs"))
    {
        return shaped_text::failure(*error);
    }

    return shaped_text::success(std::move(result));
}
} // namespace atlas::ui_text::detail
