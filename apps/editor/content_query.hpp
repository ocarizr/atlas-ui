/** @file @brief Compiled Content Browser name and type filters. */
#pragma once
#include <atlas/assets/catalog.hpp>
#include <bitset>
#include <functional>

namespace atlas::editor
{
inline constexpr std::size_t content_type_count =
    static_cast<std::size_t>(assets::asset_type::palette) + 1;
using content_types = std::bitset<content_type_count>;

struct content_query
{
    content_types types;
    std::string names;
    std::string error;
    std::vector<std::function<bool(std::string_view)>> predicates;

    [[nodiscard]] bool matches(assets::asset_type type, std::string_view name) const;
    [[nodiscard]] std::string with_type_toggled(assets::asset_type type) const;
    [[nodiscard]] std::string without_names() const;
};

[[nodiscard]] content_query parse_content_query(std::string_view query);
[[nodiscard]] std::string fold_content_name(std::string_view name);
[[nodiscard]] bool content_in_folder(std::string_view path, std::string_view folder);
} // namespace atlas::editor
