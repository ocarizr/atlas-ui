/**
 * @file
 * @brief Standalone definition preparation for the reusable ViewModel runtime.
 */
#pragma once
#include <atlas/mvvm/schema.hpp>
#include <atlas/result/result.hpp>
#include <cstddef>

namespace atlas::mvvm_content
{
/// @brief Structural errors reported before semantic schema compilation.
enum class prepared_errc : std::uint8_t
{
    truncated,       ///< An input field extends beyond its enclosing record.
    byte_limit,      ///< Document exceeds the total wire budget.
    signature,       ///< Wrong prepared document kind.
    version,         ///< Unsupported wire revision.
    extent,          ///< Declared and available payload lengths differ.
    checksum,        ///< The payload differs from the envelope checksum.
    count_limit,     ///< A string or sequence exceeds its protocol limit.
    invalid_boolean, ///< Noncanonical boolean.
    invalid_number,  ///< Nonfinite floating point value.
    invalid_choice,  ///< Unknown wire enumeration.
    invalid_text,    ///< Invalid UTF-8 or XML scalar.
    trailing         ///< Unconsumed bytes after the final field.
};

/// @brief First wire failure with its absolute position and applicable bound.
struct prepared_error
{
    prepared_errc code; ///< Structural cause.
    std::size_t offset; ///< Zero-based byte in the complete envelope.
    std::size_t limit;  ///< Available bytes or allowed field maximum.
};

using prepared_read = result<mvvm::definition, prepared_error>; ///< Only complete wire records.

/// @brief Read a complete definition without publishing a schema. Allocation may still fail.
[[nodiscard]] prepared_read try_read_prepared(std::span<const std::byte> bytes);

/// @brief Distinguish wire damage from semantic rejection of a complete definition.
using codec_error = std::variant<prepared_error, mvvm::schema_error>;
using encoded_definition = result<std::vector<std::byte>, codec_error>; ///< Sealed AVMP.
using decoded_schema = result<mvvm::schema, codec_error>; ///< Valid immutable metadata.

/// @brief Validate before sealing. No prefix is published on a failed write.
[[nodiscard]] encoded_definition try_encode_prepared(const mvvm::definition& source);
/// @brief Compile only after the complete envelope and payload pass admission.
[[nodiscard]] decoded_schema try_decode_prepared(std::span<const std::byte> bytes);

/// @brief Validate and write a bounded prepared ViewModel definition.
[[nodiscard]] std::vector<std::byte> encode_prepared(const mvvm::definition& source);
/// @brief Decode and compile immutable ViewModel schema metadata without XML parsing.
[[nodiscard]] mvvm::schema decode_prepared(std::span<const std::byte> bytes);
} // namespace atlas::mvvm_content
