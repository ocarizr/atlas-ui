/** @file @brief Candidate-local element index shared with descriptor validation. */
#pragma once
#include "link_validation.hpp"
#include <atlas/ui_content/document.hpp>
#include <map>
#include <set>

namespace atlas::ui_content::detail
{
/// @brief Positions borrow only the document under validation.
struct location
{
    const element* source; ///< Authoring data used by scrollbar checks.
    std::size_t depth;     ///< Checked root-relative depth.
    std::size_t index;     ///< Position in declaration order.
};

using locations = std::map<std::string_view, location>; ///< No persistent tree handles.
using model_names = std::set<std::string_view>;         ///< Document-local contexts.

/// @brief Validate model action payloads before any runtime binding.
link_result check_actions(const element& node, const model_names& models, std::size_t index);

/// @brief Enforce common document budgets before allocating index storage.
bool within_link_limits(const document& source) noexcept;
/// @brief Reject malformed or repeated model contexts.
link_result index_model(const std::string& name, model_names& models);
/// @brief Index an element after checking its parent and depth.
link_result index_element(const element& node, locations& seen);
/// @brief Resolve forward edges only once every sibling has been indexed.
link_result check_boundaries(const document& source, const locations& seen);
} // namespace atlas::ui_content::detail
