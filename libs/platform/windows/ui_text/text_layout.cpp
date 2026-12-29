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

/// @brief Keep a per-call memory loader registered until all derived layouts are gone.
struct project_font
{
    ComPtr<IDWriteFactory5> factory;              ///< Native in-memory font API.
    ComPtr<IDWriteInMemoryFontFileLoader> loader; ///< Registered during one shape.
    ComPtr<IDWriteFontCollection1> collection;    ///< Isolated from installed fonts.

    /// @brief Discard registration even on invalid project data.
    ~project_font()
    {
        collection.Reset();
        if (loader && factory)
        {
            factory->UnregisterFontFileLoader(loader.Get());
        }
    }

    /// @brief Prefer the first family in the referenced project file.
    bool open(IDWriteFactory4& source, std::string_view bytes, std::wstring& name)
    {
        ComPtr<IDWriteFontFile> file;
        ComPtr<IDWriteFontSetBuilder1> builder;
        ComPtr<IDWriteFontSet> set;
        ComPtr<IDWriteFontFamily> family;
        ComPtr<IDWriteLocalizedStrings> names;
        UINT32 size = 0;
        if (bytes.empty() || FAILED(source.QueryInterface(IID_PPV_ARGS(&factory))) ||
            FAILED(factory->CreateInMemoryFontFileLoader(&loader)) ||
            FAILED(factory->RegisterFontFileLoader(loader.Get())) ||
            FAILED(loader->CreateInMemoryFontFileReference(
                factory.Get(), bytes.data(), static_cast<UINT32>(bytes.size()), nullptr, &file)) ||
            FAILED(factory->CreateFontSetBuilder(&builder)) ||
            FAILED(builder->AddFontFile(file.Get())) || FAILED(builder->CreateFontSet(&set)) ||
            FAILED(factory->CreateFontCollectionFromFontSet(set.Get(), &collection)) ||
            !collection->GetFontFamilyCount() || FAILED(collection->GetFontFamily(0, &family)) ||
            FAILED(family->GetFamilyNames(&names)) || FAILED(names->GetStringLength(0, &size)) ||
            size > 256)
        {
            return false;
        }

        std::wstring actual(size + 1, L'\0');
        if (FAILED(names->GetString(0, actual.data(), size + 1)))
        {
            return false;
        }

        actual.resize(size);
        name = std::move(actual);
        return true;
    }
};

/// @brief Count native positions only after validating the entire UTF-8 paragraph.
UINT32 units(std::string_view text)
{
    return text.empty() ? 0U
                        : static_cast<UINT32>(
                              MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                                  static_cast<int>(text.size()), nullptr, 0));
}

/// @brief Resolve byte offsets using the same UTF-16 conversion as the native layout.
bool editing_geometry(IDWriteTextLayout& layout, const text_request& request, text_layout& output)
{
    if (request.caret)
    {
        FLOAT x = 0, y = 0;
        DWRITE_HIT_TEST_METRICS metrics{};
        if (FAILED(layout.HitTestTextPosition(units(request.text.substr(0, *request.caret)), FALSE,
                                              &x, &y, &metrics)))
        {
            return false;
        }

        output.caret = ui::layout_rect{x, y, 1, metrics.height};
    }

    if (request.selection_size)
    {
        const auto start = units(request.text.substr(0, request.selection_start));
        const auto length =
            units(request.text.substr(request.selection_start, request.selection_size));
        UINT32 count = 0;
        layout.HitTestTextRange(start, length, 0, 0, nullptr, 0, &count);
        std::vector<DWRITE_HIT_TEST_METRICS> runs;
        runs.resize(count);
        if (FAILED(layout.HitTestTextRange(start, length, 0, 0, runs.data(), count, &count)))
        {
            return false;
        }

        for (const auto& run : runs)
        {
            output.selection.push_back({run.left, run.top, run.width, run.height});
        }
    }

    return true;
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

/// @brief DirectWrite keeps the effect alive for every glyph and decoration callback.
bool set_color(IDWriteTextLayout& layout, DWRITE_TEXT_RANGE range, std::array<float, 4> color)
{
    const auto effect = Microsoft::WRL::Make<glyph_color>();
    if (!effect)
    {
        return false;
    }

    effect->value = color;
    return SUCCEEDED(layout.SetDrawingEffect(effect.Get(), range));
}

/// @brief Apply a complete run to one native paragraph without breaking wrapping or bidi.
bool apply_runs(IDWriteFactory4& source, IDWriteTextLayout& layout, const text_request& request,
                std::span<const ui::text_run> runs, text_layout& result)
{
    ComPtr<IDWriteFontCollection> system;
    if (!runs.empty() && FAILED(source.GetSystemFontCollection(&system)))
    {
        return false;
    }

    std::size_t cursor = 0;
    UINT32 position = 0;
    for (const auto& run : runs)
    {
        position += units(request.text.substr(cursor, run.start - cursor));
        const DWRITE_TEXT_RANGE range{position, units(request.text.substr(run.start, run.length))};
        cursor = run.start + run.length;
        position += range.length;
        const auto& style = run.style;
        auto family = utf16(style.family);
        text_layout resolution;
        if (!family || font_family(source, *family, resolution))
        {
            return false;
        }

        if (resolution.family_substituted)
        {
            result.family_substituted = true;
            family = utf16(style.fallback);
            if (!family || font_family(source, *family, resolution))
            {
                return false;
            }
        }

        if (FAILED(layout.SetFontCollection(system.Get(), range)) ||
            FAILED(layout.SetFontFamilyName(family->c_str(), range)) ||
            FAILED(layout.SetFontSize(style.size, range)) ||
            FAILED(layout.SetFontWeight(static_cast<DWRITE_FONT_WEIGHT>(style.weight), range)) ||
            FAILED(layout.SetFontStyle(
                style.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL, range)) ||
            FAILED(layout.SetUnderline(style.underline, range)) ||
            FAILED(layout.SetStrikethrough(style.strike, range)) ||
            !set_color(layout, range, style.color))
        {
            return false;
        }
    }

    return true;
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

/// @brief Resolve the project collection and installed fallback before creating a layout.
std::optional<text_error> create_format(IDWriteFactory4& source, const text_request& request,
                                        project_font& project, text_layout& result,
                                        ComPtr<IDWriteTextFormat>& format)
{
    const auto locale = utf16(request.locale);
    auto family = utf16(request.family);
    if (!locale || !family)
    {
        return text_error{text_errc::encoding, "convert font name"};
    }

    const bool loaded = project.open(source, request.font_bytes, *family);
    if (!loaded)
    {
        if (const auto error = font_family(source, *family, result))
        {
            return error;
        }

        if (result.family_substituted)
        {
            family = utf16(request.fallback);
            if (!family)
            {
                return text_error{text_errc::encoding, "convert fallback"};
            }

            if (const auto error = font_family(source, *family, result))
            {
                return error;
            }
        }

        result.family_substituted |= !request.font_bytes.empty();
    }

    if (const auto error = check(
            source.CreateTextFormat(
                family->c_str(), loaded ? project.collection.Get() : nullptr,
                static_cast<DWRITE_FONT_WEIGHT>(request.weight),
                request.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, request.size, locale->c_str(), format.GetAddressOf()),
            "create text format"))
    {
        return error;
    }

    if (const auto error =
            check(format->SetWordWrapping(request.wrap ? DWRITE_WORD_WRAPPING_WRAP
                                                       : DWRITE_WORD_WRAPPING_NO_WRAP),
                  "set text wrapping"))
    {
        return error;
    }

    if (request.right_to_left)
    {
        if (const auto error =
                check(format->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT),
                      "set paragraph direction"))
        {
            return error;
        }
    }

    return std::nullopt;
}
} // namespace

/// @brief The selected Windows build supports native shaping.
bool backend_available() noexcept
{
    return true;
}

/// @brief DirectWrite chooses runs, fallback, wrapping and base-direction positioning.
shaped_text shape_native(const text_request& request, std::span<const ui::text_run> runs) noexcept
{
    const auto text = utf16(request.text);
    if (!text)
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
    project_font project;
    ComPtr<IDWriteTextFormat> format;
    if (const auto error = create_format(source, request, project, result, format))
    {
        return shaped_text::failure(*error);
    }

    ComPtr<IDWriteTextLayout> layout;
    if (const auto error = check(
            source.CreateTextLayout(text->data(), static_cast<UINT32>(text->size()), format.Get(),
                                    request.width, 32768.f, layout.GetAddressOf()),
            "shape UI text"))
    {
        return shaped_text::failure(*error);
    }

    const DWRITE_TEXT_RANGE range{0, static_cast<UINT32>(text->size())};
    if ((request.underline && FAILED(layout->SetUnderline(TRUE, range))) ||
        (request.strike && FAILED(layout->SetStrikethrough(TRUE, range))) ||
        FAILED(layout->SetTextAlignment(
            request.alignment == ui::paragraph_alignment::center ? DWRITE_TEXT_ALIGNMENT_CENTER
            : request.alignment == ui::paragraph_alignment::end  ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                                                : DWRITE_TEXT_ALIGNMENT_LEADING)) ||
        (request.color != std::array<float, 4>{1, 1, 1, 1} &&
         !set_color(*layout.Get(), range, request.color)) ||
        !apply_runs(source, *layout.Get(), request, runs, result) ||
        !editing_geometry(*layout.Get(), request, result))
    {
        return shaped_text::failure(text_error{text_errc::backend, "style text layout"});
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
