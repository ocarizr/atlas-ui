/** @file @brief Private shared checks for authored UI and Flow identifiers. */
#pragma once
#include <algorithm>
#include <atlas/ui_content/link_validation.hpp>

namespace atlas::ui_content::detail
{
/// @brief Keep local names portable, bounded and distinct from native paths.
inline bool valid_link_id(std::string_view id) noexcept
{
    return !id.empty() && id.size() <= 64 &&
           std::ranges::all_of(id,
                               [](char ch)
                               {
                                   return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                                          (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
                               });
}

/// @brief Copy only the bounded owner ID. Field names always come from static literals.
inline link_result rejected(link_errc code, std::string_view id, std::string_view field,
                            std::size_t index)
{
    return link_result::failure(link_error{code, std::string{id.substr(0, 64)}, field, index});
}
} // namespace atlas::ui_content::detail
