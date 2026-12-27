/** @file @brief Shared limits and document-local validation for all authoring inputs. */
#pragma once
#include <algorithm>
#include <atlas/ui_content/document.hpp>
#include <set>

namespace atlas::ui_content::detail
{
bool validate_grids(const document& source); ///< Validate cell ownership, topology and occupancy.
inline constexpr std::size_t max_document_bytes = std::size_t{4} * 1024 * 1024; ///< XML ceiling.
inline constexpr std::size_t max_elements = 4096; ///< Maximum UI tree size.
inline constexpr std::size_t max_models = 64;     ///< Maximum simultaneously named models.
inline constexpr std::size_t max_depth = 64;      ///< Maximum UI input route depth.
bool validate(const document& source); ///< Validate identities and local descriptor references.

/// @brief Select the wire version needed to encode Caption targets.
inline bool has_text_bindings(const document& source)
{
    return std::ranges::any_of(source.elements,
                               [](const auto& node)
                               {
                                   return std::ranges::any_of(node.properties,
                                                              [](const auto& route)
                                                              {
                                                                  return route.binding.target ==
                                                                         ui::property::text;
                                                              });
                               });
}

std::set<assets::asset_ref>
widget_sources(const document& source); ///< Direct and generated widget dependencies.
bool has_widget_instances(
    const document& source); ///< Whether direct placements need versioned encoding.
} // namespace atlas::ui_content::detail
