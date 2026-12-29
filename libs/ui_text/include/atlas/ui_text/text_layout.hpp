/**
 * @file
 * @brief SDK-free shaping, logical measurement and monochrome glyph coverage.
 */
#pragma once
#include <atlas/result/result.hpp>
#include <atlas/ui/layout_types.hpp>
#include <atlas/ui/text_box.hpp>
#include <span>
#include <string_view>
#include <vector>

namespace atlas::ui_text
{
/// @brief Layout dimensions are logical DIPs; DPI affects coverage density.
struct text_request
{
    std::string_view text;                ///< UTF-8 including line breaks.
    std::string_view family = "Segoe UI"; ///< Installed font family, with system fallback.
    std::string_view locale = "en-US";    ///< DirectWrite locale name.
    float size = 16;                      ///< Font size in DIPs.
    float width = 4096;                   ///< Layout width in DIPs.
    float dpi = 96;                       ///< Physical pixels per logical 96 DIPs.
    bool wrap = true;                     ///< Wrap using native line break opportunities.
    bool right_to_left = false; ///< Base paragraph direction; mixed runs are shaped natively.
    bool ellipsis = false;      ///< Mark visually trimmed text at the layout's horizontal boundary.
    std::string_view fallback = "Segoe UI"; ///< Installed fallback before the system default.
    std::uint32_t weight = 400;             ///< OpenType weight.
    bool italic = false;                    ///< Slanted face.
    bool underline = false;                 ///< Underline paragraphs.
    bool strike = false;                    ///< Strike through paragraphs.
    ui::paragraph_alignment alignment{};    ///< Logical line alignment.
    std::string_view font_bytes{};          ///< Optional immutable streamed font during shaping.
    std::optional<std::size_t> caret{};     ///< UTF-8 insertion point when focused.
    std::size_t selection_start = 0;        ///< UTF-8 selection start.
    std::size_t selection_size = 0;         ///< UTF-8 selection length.
    std::array<float, 4> color{1, 1, 1, 1}; ///< Base glyph color before label tint.
};

/// @brief One reusable grayscale glyph mask.
struct glyph_bitmap
{
    std::uint32_t width = 0;            ///< Physical pixel width.
    std::uint32_t height = 0;           ///< Physical pixel height.
    std::vector<std::uint8_t> coverage; ///< Tight rows, 0 transparent to 255 opaque.
};

/// @brief Position of a rasterized glyph after native layout and shaping.
struct glyph_placement
{
    ui::layout_rect bounds;                 ///< Ink bounds relative to the label origin in DIPs.
    std::size_t bitmap = 0;                 ///< Index into the layout's reusable masks.
    std::array<float, 4> color{1, 1, 1, 1}; ///< Straight RGBA before label tint.
};

/// @brief Owned value-only measurement and coverage, safe to pass between owner phases.
struct text_layout
{
    ui::layout_extent size;  ///< Logical content size including trailing whitespace.
    std::uint32_t lines = 0; ///< Native line count.
    std::size_t faces = 0;   ///< Distinct native faces used for visible and invisible glyphs.
    std::size_t missing_glyphs = 0;    ///< Unmapped glyphs emitted by native fallback.
    bool family_substituted = false;   ///< Requested family was absent from the system collection.
    std::vector<glyph_bitmap> bitmaps; ///< Rasterized masks reused within this layout.
    std::vector<glyph_placement> glyphs;      ///< Native run order, with empty masks omitted.
    std::optional<ui::layout_rect> caret{};   ///< Native insertion rectangle.
    std::vector<ui::layout_rect> selection{}; ///< One rectangle per visual segment.
};

/// @brief Stable reasons for rejecting a text request before publication.
enum class text_errc : std::uint8_t
{
    request,      ///< Invalid text, dimensions or font options.
    encoding,     ///< Invalid UTF-8 or failed conversion.
    unavailable,  ///< Native shaping is unavailable.
    backend,      ///< Native layout or rasterization failed.
    glyph_limit,  ///< Orientation, count or coverage bound exceeded.
    owner,        ///< Operation attempted from another thread.
    localization, ///< Context rejected resolution or registration.
    storage,      ///< Native capture allocation refused.
    page_limit,   ///< Page or byte budget exhausted.
    invalid_mask, ///< A bitmap or placement cannot be packed.
    label_index   ///< Requested label lies outside the atlas.
};

/// @brief SDK-free diagnostics with the failed operation and native code when available.
struct text_error
{
    text_errc code;          ///< Distinct portable reason for rejection.
    const char* operation;   ///< Static operation name.
    std::int32_t status = 0; ///< Native status or localization reason.
};

using shaped_text = result<text_layout, text_error>; ///< Only complete glyph layouts are published.

/// @brief Report whether this build includes the native shaping backend.
[[nodiscard]] bool available() noexcept;
/// @brief Shape and rasterize one bounded label synchronously using the installed font collection.
[[nodiscard]] shaped_text shape(const text_request& request,
                                const diagnostics::services& sinks = {}) noexcept;
/// @brief Shape a live field using the same policy in any host.
shaped_text shape_text_box(const ui::text_box& field, float width, float dpi, bool focused);
} // namespace atlas::ui_text
