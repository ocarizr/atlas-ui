/** @file @brief Capture positioned DirectWrite glyphs without exposing SDK objects. */
#include "glyph_capture.hpp"
#include <algorithm>
#include <cmath>

namespace atlas::ui_text::detail
{
/// @brief Keep every captured object valid only during the synchronous layout call.
glyph_capture::glyph_capture(IDWriteFactory4& factory, float density, text_layout& result)
    : factory_{factory}, density_{density}, result_{result}
{
}

/// @brief Positions are aligned at raster publication, independently from native layout metrics.
HRESULT __stdcall glyph_capture::IsPixelSnappingDisabled(void*, BOOL* disabled) noexcept
{
    *disabled = TRUE;
    return S_OK;
}

/// @brief The label lives in untransformed logical coordinates.
HRESULT __stdcall glyph_capture::GetCurrentTransform(void*, DWRITE_MATRIX* transform) noexcept
{
    *transform = {1, 0, 0, 1, 0, 0};
    return S_OK;
}

/// @brief Keep DPI explicit even though layout origins are unsnapped.
HRESULT __stdcall glyph_capture::GetPixelsPerDip(void*, FLOAT* density) noexcept
{
    *density = density_;
    return S_OK;
}

/// @brief Convert a shaped run to positioned masks without unwinding through COM.
HRESULT __stdcall glyph_capture::DrawGlyphRun(void*, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE mode,
                                              const DWRITE_GLYPH_RUN* run,
                                              const DWRITE_GLYPH_RUN_DESCRIPTION*,
                                              IUnknown* effect) noexcept
{
    if (!failure_)
    {
        const auto first = result_.glyphs.size();
        failure_ = capture({x, y}, mode, *run);
        if (effect)
        {
            for (auto i = first; i < result_.glyphs.size(); ++i)
            {
                result_.glyphs[i].color = static_cast<glyph_color*>(effect)->value;
            }
        }
    }

    return failure_ ? E_FAIL : S_OK;
}

/// @brief Stretch one opaque texel over the decoration supplied by DirectWrite.
HRESULT __stdcall glyph_capture::DrawUnderline(void*, FLOAT x, FLOAT y,
                                               const DWRITE_UNDERLINE* line,
                                               IUnknown* effect) noexcept
{
    result_.glyphs.push_back(
        {{x, y + line->offset, line->width, line->thickness}, result_.bitmaps.size()});
    if (effect)
    {
        result_.glyphs.back().color = static_cast<glyph_color*>(effect)->value;
    }

    result_.bitmaps.push_back({1, 1, {255}});
    return S_OK;
}

/// @brief Strike geometry uses the same atlas as glyph coverage.
HRESULT __stdcall glyph_capture::DrawStrikethrough(void*, FLOAT x, FLOAT y,
                                                   const DWRITE_STRIKETHROUGH* line,
                                                   IUnknown* effect) noexcept
{
    result_.glyphs.push_back(
        {{x, y + line->offset, line->width, line->thickness}, result_.bitmaps.size()});
    if (effect)
    {
        result_.glyphs.back().color = static_cast<glyph_color*>(effect)->value;
    }

    result_.bitmaps.push_back({1, 1, {255}});
    return S_OK;
}

/// @brief No embedded native drawing objects are accepted in a text request.
HRESULT __stdcall glyph_capture::DrawInlineObject(void* context, FLOAT x, FLOAT y,
                                                  IDWriteInlineObject* object, BOOL sideways,
                                                  BOOL right_to_left, IUnknown* effect) noexcept
{
    return object ? object->Draw(context, this, x, y, sideways, right_to_left, effect) : E_POINTER;
}

/// @brief Cache each glyph at the native face and scaled em size chosen by the shaper.
std::optional<text_error> glyph_capture::capture(D2D1_POINT_2F origin, DWRITE_MEASURING_MODE mode,
                                                 const DWRITE_GLYPH_RUN& run) noexcept
{
    constexpr std::size_t max_glyphs = 16384;
    if (run.glyphCount > max_glyphs - visited_ || run.isSideways)
    {
        return text_error{text_errc::glyph_limit, "validate glyph run"};
    }

    visited_ += run.glyphCount;
    if (run.glyphCount == 0)
    {
        return std::nullopt;
    }

    const auto found = std::ranges::find_if(faces_,
                                            [&](const auto& face)
                                            {
                                                return face.Get() == run.fontFace;
                                            });
    const auto face_index = static_cast<std::size_t>(found - faces_.begin());
    if (found == faces_.end())
    {
        faces_.emplace_back(run.fontFace);
        result_.faces = faces_.size();
    }

    std::vector<D2D1_POINT_2F> positions(run.glyphCount);
    if (const auto error =
            check(factory_.ComputeGlyphOrigins(&run, mode, origin, nullptr, positions.data()),
                  "resolve glyph origins"))
    {
        return error;
    }

    constexpr float zero = 0;
    for (std::size_t i = 0; i < positions.size(); ++i)
    {
        const auto id = run.glyphIndices[i];
        result_.missing_glyphs += static_cast<std::size_t>(id == 0);
        const auto [entry, inserted] = cache_.try_emplace({face_index, run.fontEmSize, id});
        if (inserted)
        {
            const DWRITE_GLYPH_RUN single{run.fontFace, run.fontEmSize, 1,     &id,
                                          &zero,        nullptr,        FALSE, 0};
            const auto drawn =
                rasterize(factory_, single, density_, result_.bitmaps, coverage_bytes_);
            if (const auto* error = drawn.error_if())
            {
                return *error;
            }

            entry->second = *drawn.value_if();
        }

        const auto& ink = entry->second.ink;
        if (ink.right > ink.left && ink.bottom > ink.top)
        {
            const float left = std::round(positions[i].x * density_) + static_cast<float>(ink.left);
            const float top = std::round(positions[i].y * density_) + static_cast<float>(ink.top);
            result_.glyphs.push_back({{left / density_, top / density_,
                                       static_cast<float>(ink.right - ink.left) / density_,
                                       static_cast<float>(ink.bottom - ink.top) / density_},
                                      entry->second.bitmap});
        }
    }

    return std::nullopt;
}
} // namespace atlas::ui_text::detail
