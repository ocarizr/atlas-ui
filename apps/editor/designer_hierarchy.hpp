/** @file @brief Authored hierarchy rows and placement vocabulary shared by Designer controls. */
#pragma once
#include "document_session.hpp"
#include <set>

namespace atlas::editor::designer_hierarchy
{
/// @brief Drag type for built-in element presets.
inline constexpr std::string_view builtin_payload = "atlas.editor.builtin";
/// @brief Drag type for stable authored element IDs.
inline constexpr std::string_view element_payload = "atlas.editor.element";

/// @brief One visible authoring row in display order.
struct hierarchy_row
{
    /// @brief Borrowed descriptor for this composition.
    const ui_content::element* node;
    /// @brief Nesting relative to the document root.
    std::size_t depth;
    /// @brief Whether an expansion toggle is meaningful.
    bool has_children;
};

/// @brief Traverse siblings in authored order and retain ancestors of search matches.
std::vector<hierarchy_row> hierarchy_rows(const ui_content::document& document,
                                          const std::set<std::string, std::less<>>& collapsed,
                                          std::string query);

/// @brief Show a display name while retaining the ID in the command.
std::string row_label(const ui_content::element& node);

/// @brief Resolve the library label used in controls and payloads.
std::optional<element_type> builtin(std::string_view name);

/// @brief Decode the placement recorded on a hierarchy target.
hierarchy_position position(float value);
} // namespace atlas::editor::designer_hierarchy
