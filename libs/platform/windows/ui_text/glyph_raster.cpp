/** @file @brief DirectWrite grayscale coverage of one pixel-aligned glyph. */
#include "glyph_capture.hpp"

namespace atlas::ui_text::detail
{
/// @brief Create an SDK grayscale mask with finite physical dimensions and a bounded byte budget.
result<rasterized_glyph, text_error> rasterize(IDWriteFactory4& factory,
                                               const DWRITE_GLYPH_RUN& run, float density,
                                               std::vector<glyph_bitmap>& bitmaps,
                                               std::size_t& coverage_bytes) noexcept
{
    /// @brief A complete raster or native failure.
    using captured = result<rasterized_glyph, text_error>;
    const DWRITE_MATRIX scale{density, 0, 0, density, 0, 0};
    Microsoft::WRL::ComPtr<IDWriteGlyphRunAnalysis> analysis;
    if (const auto error =
            check(factory.CreateGlyphRunAnalysis(
                      &run, &scale, DWRITE_RENDERING_MODE1_NATURAL_SYMMETRIC,
                      DWRITE_MEASURING_MODE_NATURAL, DWRITE_GRID_FIT_MODE_DISABLED,
                      DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE, 0, 0, analysis.GetAddressOf()),
                  "analyze glyph"))
    {
        return captured::failure(*error);
    }

    constexpr auto format = DWRITE_TEXTURE_ALIASED_1x1;
    rasterized_glyph glyph;
    if (const auto error =
            check(analysis->GetAlphaTextureBounds(format, &glyph.ink), "measure glyph mask"))
    {
        return captured::failure(*error);
    }

    const auto width = glyph.ink.right - glyph.ink.left;
    const auto height = glyph.ink.bottom - glyph.ink.top;
    if (width <= 0 || height <= 0)
    {
        return captured::success(glyph);
    }

    if (width > 2046 || height > 2046)
    {
        return captured::failure(text_error{text_errc::glyph_limit, "validate glyph mask extent"});
    }

    const auto bytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    constexpr std::size_t max_bytes = std::size_t{16} * 1024 * 1024;
    if (bytes > max_bytes - coverage_bytes)
    {
        return captured::failure(text_error{text_errc::glyph_limit, "reserve glyph coverage"});
    }

    glyph_bitmap bitmap{static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height),
                        std::vector<std::uint8_t>(bytes)};
    if (const auto error =
            check(analysis->CreateAlphaTexture(format, &glyph.ink, bitmap.coverage.data(),
                                               static_cast<UINT32>(bytes)),
                  "rasterize glyph mask"))
    {
        return captured::failure(*error);
    }

    coverage_bytes += bytes;
    glyph.bitmap = bitmaps.size();
    bitmaps.push_back(std::move(bitmap));
    return captured::success(glyph);
}
} // namespace atlas::ui_text::detail
