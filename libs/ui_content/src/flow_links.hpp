/** @file @brief Candidate-local indexes for checked Flow topology and legacy validation. */
#pragma once
#include "link_validation.hpp"
#include <atlas/ui_content/flow.hpp>
#include <map>

namespace atlas::ui_content::detail
{
/// @brief Identity lookups borrow declarations only during a single preflight.
template <class T> using flow_table = std::map<std::string_view, const T*, std::less<>>;

/// @brief Preserve stable source order separately from indexed lookup.
struct flow_index
{
    flow_table<flow_region> regions;       ///< Explicit viewport and owned child regions.
    flow_table<flow_screen> screens;       ///< Screen declarations.
    flow_table<flow_parameter> parameters; ///< Exact typed defaults.
};

/// @brief Validate all edges before planning a route or inspecting presentation policy.
link_result index_flow(const flow_document& source, flow_index& graph);

/// @brief Validate both topology and presentation before accepting a prepared Flow.
bool valid_flow(const flow_document& source);

/// @brief Traverse the checked graph, optionally applying authored gate defaults.
using flow_paths = std::map<std::string_view, std::vector<std::string>>;
flow_paths walk_flow(const flow_document& source, const flow_index& graph, std::string_view from,
                     bool check_guards); ///< Empty edges are implicit child region activation.
} // namespace atlas::ui_content::detail
