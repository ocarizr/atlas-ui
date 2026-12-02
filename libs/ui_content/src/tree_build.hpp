/** @file @brief Authoring-to-runtime element identity resolution. */
#pragma once
#include <atlas/ui_content/document.hpp>
#include <map>

namespace atlas::ui_content::detail
{
using elements = std::map<std::string, ui::element_handle, std::less<>>; ///< Live owner handles.
/// @brief Build a fresh tree and resolve sibling dependencies after all handles exist.
[[nodiscard]] elements build_tree(ui::element_tree& tree, const document& source);
/// @brief Apply one descriptor into an already open private construction command frame.
void configure_element(ui::element_tree& tree, ui::element_handle target, const element& source);
/// @brief Resolve local sibling/chrome references after all subtree handles exist.
void link_elements(ui::element_tree& tree, const elements& ids, const document& source);
} // namespace atlas::ui_content::detail
