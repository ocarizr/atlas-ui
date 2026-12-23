/**
 * @file
 * @brief Check authored relationships without constructing a tree or mounting a catalog.
 */
#pragma once
#include <atlas/result/result.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace atlas::ui_content
{
struct document;      ///< UI candidate before runtime construction.
struct flow_document; ///< Flow candidate before presentation checks.

/// @brief Distinguish structural errors from later asset or execution failures.
enum class link_errc : std::uint8_t
{
    limit,      ///< A document or ownership chain exceeds its budget.
    invalid,    ///< The declaration or reference is incompatible with its context.
    duplicate,  ///< A declaration repeats an existing identifier.
    unknown,    ///< A reference has no matching declaration.
    cycle,      ///< A layout dependency or region ownership edge closes a cycle.
    unreachable ///< A screen has no structural route from the initial screen.
};

/// @brief A stable first failure, independent of candidate lifetime.
struct link_error
{
    link_errc code;         ///< Reason for rejection.
    std::string id;         ///< Declaration ID, bounded to 64 bytes. Empty for document limits.
    std::string_view field; ///< Static field name within the declaration.
    std::size_t index;      ///< Zero-based declaration position within its collection.
};

using link_result = result<void, link_error>; ///< Successful preflight or first failed link.

/// @brief Check element hierarchy, sibling dependencies and model action routes.
/// Full descriptor, schema and mounted asset validation still belong to construction.
[[nodiscard]] link_result check_document_links(const document& source);

/// @brief Check declaration IDs, ownership, transitions, guards and reachability.
/// Presentation policy and typed asset validity remain part of validate_flow.
[[nodiscard]] link_result check_flow_links(const flow_document& source);
} // namespace atlas::ui_content
