/** @file @brief Shared animation source admission and persistence bounds. */
#pragma once
#include <atlas/ui_content/document.hpp>
#include <pugixml.hpp>

namespace atlas::ui_content::detail
{
inline constexpr std::size_t max_animation_clips = 32;    ///< Widget-local clip count.
inline constexpr std::size_t max_animation_tracks = 256;  ///< Scalar channels per clip.
inline constexpr std::size_t max_animation_keys = 1024;   ///< Keys per channel.
inline constexpr std::size_t max_animation_markers = 128; ///< Events per clip.

void validate_animations(const document& source); ///< Validate document-local ownership.
/// @brief Check key ordering, scalar domain and interpolation rules.
void validate_animation_track(const animation_track& track, animation_time duration);
/// @brief Read or write one strict authored animation declaration.
void animation_xml(pugi::xml_node node, authored_animation& animation, bool reading);
} // namespace atlas::ui_content::detail
