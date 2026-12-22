/**
 * @file
 * @brief Portable validated string tables and cardinal plural categories.
 */
#pragma once
#include <atlas/diagnostics/instrumentation.hpp>
#include <atlas/localization/definition.hpp>
#include <functional>
#include <string_view>

namespace atlas::localization
{
/// @brief Validate and canonicalize a bounded BCP-47-shaped tag; does not guess a locale.
[[nodiscard]] std::string normalize_tag(std::string_view tag);
/// @brief Parse at most 8 MiB of XML bytes; never open a file or infer project paths.
[[nodiscard]] definition parse_xml(std::string_view bytes, const diagnostics::services& sinks = {});
/// @brief Validate and serialize an authored table without opening a file.
[[nodiscard]] std::string write_xml(definition source);
/// @brief Platform adapter for cardinal selection; throws when no backend is available.
[[nodiscard]] plural_category select_plural(std::string_view locale, double number);
/// @brief Query whether this build includes native cardinal selection.
[[nodiscard]] bool plural_backend_available() noexcept;
/// @brief Injectable pure selector for another platform or deterministic tests.
using plural_selector = std::function<plural_category(std::string_view, double)>;
} // namespace atlas::localization
