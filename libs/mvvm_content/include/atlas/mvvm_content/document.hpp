/**
 * @file
 * @brief Streamer-buffer XML authoring and equivalent generated runtime factories. */
#pragma once
#include <atlas/mvvm/view_model.hpp>

namespace atlas::mvvm_content
{
/// @brief Bound XML/source processing separately from runtime dispatch budgets.
struct content_limits
{
    std::size_t max_bytes = 1048576; ///< Input/output XML bytes, at most 16777216.
    mvvm::schema_limits schema{};    ///< Definition/type/text bounds.
};

/// @brief First rejection at the XML or generated-source boundary.
enum class content_errc : std::uint8_t
{
    limits,           ///< Invalid caller budget.
    input_limit,      ///< XML bytes exceed the input budget.
    definition_limit, ///< Owned text exceeds the definition budget.
    collection_limit, ///< Collection or signal bound reached.
    xml_syntax,       ///< Invalid XML syntax or UTF-8.
    vocabulary,       ///< Unsupported XML structure, attribute or scalar.
    schema,           ///< Invalid semantic definition.
    factory_name,     ///< Reserved or unsafe generated identifier.
    serialization,    ///< The XML writer could not encode a complete document.
    output_limit      ///< Serialized output would exceed the budget.
};

/// @brief Diagnostics own no references to caller or parser buffers.
struct content_error
{
    content_errc code;    ///< Failing phase.
    const char* message;  ///< Diagnostic with static storage.
    std::size_t offset{}; ///< Byte position for syntax and vocabulary errors.
    std::optional<mvvm::schema_error> semantic{}; ///< Original schema rejection if applicable.
};

using parsed_definition = result<mvvm::definition, content_error>; ///< Complete source definition.
using generated_source = result<std::string, content_error>;       ///< Complete XML or C++ output.

/// @brief Parse and validate without unwinding for malformed or oversized authored content.
[[nodiscard]] parsed_definition try_parse_xml(std::string_view bytes, content_limits limits = {},
                                              const diagnostics::services& destinations = {});

/// @brief Serialize a complete XML document within the configured budget.
[[nodiscard]] generated_source try_write_xml(const mvvm::definition& source,
                                             content_limits limits = {},
                                             const diagnostics::services& destinations = {});

/// @brief Generate a C++20 factory in atlas::generated or return the first failed bound.
[[nodiscard]] generated_source
try_generate_factory_cpp(const mvvm::definition& source, std::string_view function_name,
                         content_limits limits = {},
                         const diagnostics::services& destinations = {});

/// @brief Parse borrowed UTF-8 bytes supplied by the caller/streamer; never open a path.
mvvm::definition parse_xml(std::string_view bytes, content_limits limits = {},
                           const diagnostics::services& destinations = {});
/// @brief Return canonical authored XML for the editor persistence boundary.
std::string write_xml(const mvvm::definition& source, content_limits limits = {},
                      const diagnostics::services& destinations = {});
} // namespace atlas::mvvm_content
