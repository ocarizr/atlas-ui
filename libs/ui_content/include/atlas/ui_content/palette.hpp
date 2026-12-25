/**
 * @file
 * @brief Strict palette XML, lossless prepared colors and revision-checked storage publication.
 */
#pragma once
#include <atlas/ui/palette.hpp>
#include <atlas/ui_content/instance.hpp>

namespace atlas::ui_content
{
inline constexpr std::size_t max_palette_bytes = 65536; ///< Independent source/output budget.
[[nodiscard]] std::shared_ptr<const ui::palette>
parse_palette_xml(xml_source source, const diagnostics::services& sinks = {}); ///< sRGB hex input.
[[nodiscard]] std::string
write_palette_xml(const ui::palette& source); ///< Canonical sRGB8 authoring; rounds native colors.
[[nodiscard]] std::optional<ui::rgba>
parse_color(std::string_view value) noexcept;           ///< Hex sRGB8 to linear RGBA.
[[nodiscard]] std::string format_color(ui::rgba value); ///< Linear RGBA to nearest sRGB8 hex.
/// @brief Return no record when the prepared wire budget cannot hold the palette.
[[nodiscard]] std::optional<std::vector<std::byte>> try_encode_palette(const ui::palette& source);
/// @brief Reject corrupt wire records and malformed definitions without publishing a palette.
[[nodiscard]] std::shared_ptr<const ui::palette>
try_decode_palette(std::span<const std::byte> bytes);

/// @brief Retain the exact catalog generation until the owner commits the loaded palette.
struct palette_asset
{
    streaming::read_stamp stamp;              ///< Source identity, revision and mount generation.
    std::shared_ptr<const ui::palette> value; ///< Fully validated, independent immutable candidate.
};

[[nodiscard]] std::optional<palette_asset>
load_palette(assets::asset_ref source,
             const construction& options); ///< Streamer-only read.
[[nodiscard]] bool
publish_palette(ui::palette_context& context, const palette_asset& candidate,
                const streaming::catalog_streamer& storage); ///< Reject stale publication.
} // namespace atlas::ui_content
