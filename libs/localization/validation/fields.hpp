/** @file @brief Shared field checks for table validation and legacy input adapters. */
#pragma once
#include <atlas/localization/validation.hpp>

namespace atlas::localization::detail
{
/// @brief Lowercase ASCII without consulting the process locale.
constexpr char fold(char ch) noexcept
{
    return static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch);
}

/// @brief Check syntax without allocating a normalized string.
validation_result check_tag(std::string_view tag, catalog_operation operation,
                            std::size_t table = catalog_error::absent) noexcept;

/// @brief Check bounded non-NUL UTF-8 and retain original byte positions.
validation_result check_text(std::string_view value, std::size_t limit, catalog_operation operation,
                             std::size_t table = catalog_error::absent,
                             std::size_t entry = catalog_error::absent,
                             std::size_t form = catalog_error::absent) noexcept;
} // namespace atlas::localization::detail
