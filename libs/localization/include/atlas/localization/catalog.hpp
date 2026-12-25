/**
 * @file
 * @brief Portable validated string tables and cardinal plural categories.
 */
#pragma once
#include <atlas/diagnostics/services.hpp>
#include <atlas/localization/validation.hpp>
#include <functional>
#include <string_view>

namespace atlas::localization
{
/// @brief Successful localization value or a bounded rejection with source coordinates.
template <class T> using catalog_result = result<T, catalog_error>;
using plural_result = catalog_result<plural_category>; ///< One supported category or a rejection.

/// @brief Validate and canonicalize a bounded BCP-47-shaped tag; does not guess a locale.
[[nodiscard]] catalog_result<std::string> normalize_tag(std::string_view tag) noexcept;
/// @brief Parse at most 8 MiB of XML bytes; never open a file or infer project paths.
[[nodiscard]] catalog_result<definition>
parse_xml(std::string_view bytes, const diagnostics::services& sinks = {}) noexcept;
/// @brief Validate and serialize an authored table without opening a file.
[[nodiscard]] catalog_result<std::string> write_xml(definition source) noexcept;
/// @brief Platform adapter for cardinal selection; reports missing backend explicitly.
[[nodiscard]] plural_result select_plural(std::string_view locale, double number) noexcept;
/// @brief Query whether this build includes native cardinal selection.
[[nodiscard]] bool plural_backend_available() noexcept;
/// @brief Injectable pure selector for another platform or deterministic tests.
using plural_selector = std::function<plural_result(std::string_view, double)>;
} // namespace atlas::localization
