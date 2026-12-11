/** @file @brief Compiled Content Browser name and type filters. */
#pragma once
#include <atlas/assets/catalog.hpp>
#include <bitset>
#include <functional>

namespace atlas::editor
{
/// @brief Count the catalog types available for filtering.
inline constexpr std::size_t content_type_count =
    static_cast<std::size_t>(assets::asset_type::palette) + 1;
/// @brief One checkbox state per catalog asset type.
using content_types = std::bitset<content_type_count>;

/// @brief Compiled query with its editable type and name terms.
struct content_query
{
    content_types types; ///< Selected types with an empty mask admitting all types.
    std::string names;   ///< Original name terms retained during type edits.
    std::string error;   ///< Diagnostic for malformed or incomplete input.
    std::vector<std::function<bool(std::string_view)>>
        predicates; ///< Name predicates combined with AND.

    /// @brief Apply the type and name constraints to a filename.
    [[nodiscard]] bool matches(assets::asset_type type, std::string_view name) const;
    /// @brief Serialize the filter after toggling one type.
    [[nodiscard]] std::string with_type_toggled(assets::asset_type type) const;
    /// @brief Serialize the type selection with name terms removed.
    [[nodiscard]] std::string without_names() const;
};

/// @brief Parse typed terms or retain an inline diagnostic.
[[nodiscard]] content_query parse_content_query(std::string_view query);
/// @brief Fold ASCII filename characters independently of locale.
[[nodiscard]] std::string fold_content_name(std::string_view name);
/// @brief Check whether a source belongs to a folder subtree.
[[nodiscard]] bool content_in_folder(std::string_view path, std::string_view folder);
} // namespace atlas::editor
