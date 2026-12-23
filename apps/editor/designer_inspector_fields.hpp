/** @file @brief Typed field descriptions shared by Inspector drawing and draft commits. */
#pragma once
#include "document_session.hpp"
#include <functional>
#include <variant>

namespace atlas::editor::designer_inspector
{
/// @brief An assignment that can be replayed on every selected candidate.
using field_edit = std::function<void(ui_content::element&)>;
/// @brief A parsed assignment or a static diagnostic for the draft owner.
using parsed_edit = std::variant<field_edit, std::string_view>;

/// @brief Text representation of one typed property.
struct field
{
    /// @brief Stable field name and user-facing label.
    std::string name;
    /// @brief Display unit for numeric values.
    std::string units;
    /// @brief Canonical text shown for a single value.
    std::string value;
    /// @brief Validate once before beginning a document transaction.
    std::function<parsed_edit(std::string_view)> parse;
    /// @brief Whether the selected elements have differing values.
    bool mixed = false;
};

/// @brief Resolve the primary authored selection.
const ui_content::element& selected_element(const document_session& session);

/// @brief Describe fields valid for the requested section and element.
std::vector<field> fields_for(const document_session& session, const ui_content::element& node,
                              std::string_view section);

/// @brief Intersect field availability and identify differing selected values.
std::vector<field> common_fields(const document_session& session, std::string_view section,
                                 std::span<const std::string> selected_ids);
} // namespace atlas::editor::designer_inspector
