/**
 * @file
 * @brief Named project typography and authoring operations.
 */
#pragma once
#include <atlas/ui_content/document.hpp>

namespace atlas::ui_content
{
inline constexpr std::size_t max_text_style_bytes = 16384; ///< Bounded XML asset.

/// @brief The catalog owns identity independently of this editable display name.
struct text_style_preset
{
    std::string name;         ///< Nonblank display name.
    ui::text_box_style style; ///< Complete installed-family and paragraph defaults.
};

/// @brief Capture the configured appearance without copying text or editing policy.
std::optional<text_style_preset> create_text_style(std::string name,
                                                   const ui::text_box_style& style);
/// @brief Replace defaults atomically, retaining the display name.
bool update_text_style(text_style_preset& preset, const ui::text_box_style& style);
/// @brief Bind a field, retaining selected field properties and rich formatting differences.
bool apply_text_style(text_box_definition& box, assets::asset_ref source, std::uint32_t local = 0);
/// @brief Materialize inherited values without modifying the authored definition.
std::optional<ui::text_box_options> resolve_text_style(const text_box_definition& box,
                                                       const text_style_preset& preset);
/// @brief Freeze the current appearance and remove the reference.
bool detach_text_style(text_box_definition& box, const text_style_preset& preset);
/// @brief Check mask extents and typed identity before serialization or composition.
bool valid_text_binding(const text_box_definition& box);
/// @brief Decode a strict versioned project asset.
std::optional<text_style_preset> parse_text_style_xml(std::string_view bytes);
/// @brief Emit canonical UTF-8 or an empty string for invalid input.
std::string write_text_style_xml(const text_style_preset& preset);
} // namespace atlas::ui_content
