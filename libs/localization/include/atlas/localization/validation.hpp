/**
 * @file
 * @brief Allocation-free validation of authored localization tables.
 */
#pragma once
#include <atlas/localization/definition.hpp>
#include <atlas/result/result.hpp>
#include <span>
#include <string_view>

namespace atlas::localization
{
/// @brief Stable domain codes, independent of presentation and exception types.
enum class catalog_errc : std::uint8_t
{
    language_count = 1,        ///< Empty or oversized catalog.
    tag_length = 2,            ///< Tag outside the byte bounds.
    invalid_subtag = 3,        ///< Invalid character or segment length.
    empty_subtag = 4,          ///< Missing final segment.
    duplicate_language = 5,    ///< Repeated normalized tag.
    message_count = 6,         ///< Table exceeds the message limit.
    invalid_direction = 7,     ///< Unknown paragraph direction.
    missing_fallback = 8,      ///< No matching table.
    insufficient_space = 9,    ///< Retry with required_slots.
    text_limit = 10,           ///< Field exceeds its byte limit.
    invalid_utf8 = 11,         ///< Invalid leading byte or NUL.
    truncated_utf8 = 12,       ///< Incomplete sequence.
    invalid_continuation = 13, ///< Invalid continuation byte.
    invalid_scalar = 14,       ///< Overlong, surrogate or out-of-range scalar.
    empty_key = 15,            ///< Key has no bytes.
    invalid_message = 16,      ///< Literal or plural invariant violated.
    decoded_limit = 17,        ///< Aggregate byte budget exceeded.
    duplicate_key = 18,        ///< Repeated key in one language.
    unknown_key = 19,          ///< Name absent from the fallback schema.
    xml_syntax,                ///< XML is malformed.
    xml_structure,             ///< Unexpected markup, attributes, declarations or category.
    xml_character,             ///< Character forbidden in XML.
    serialization,             ///< Output construction failed.
    output_limit,              ///< XML serialization exceeds the wire budget.
    invalid_selector,          ///< Selector is empty or returned an unknown cardinal category.
    nonfinite_count,           ///< Floating-point count must be finite.
    missing_count,             ///< Plural selection requires a number.
    plural_unavailable,        ///< Backend is absent or cannot create rules.
    plural_failure,            ///< Backend rejected selection or supplied an unknown category.
    wrong_owner,               ///< Context access is thread-affine.
    notifying,                 ///< Recursive mutation during notification.
    invalid_handle,            ///< Foreign or malformed key handle.
    cancelled,                 ///< Reload cancelled before publication.
    schema_changed,            ///< Reload would invalidate stable key handles.
    observer_limit,            ///< Too many live subscriptions.
    invalid_observer,          ///< Empty observer callback.
    exhausted                  ///< Context identity or revision would wrap.
};

/// @brief Validation step that rejected the input.
enum class catalog_operation : std::uint8_t
{
    catalog,   ///< Table admission.
    fallback,  ///< Fallback tag or selection.
    language,  ///< Table metadata.
    schema,    ///< Fallback index or key membership.
    message,   ///< Message invariants.
    key,       ///< Key bytes.
    literal,   ///< Literal bytes.
    form,      ///< Plural form bytes.
    parse,     ///< XML input.
    serialize, ///< XML output.
    select,    ///< Cardinal rule selection.
    context,   ///< Context admission or access.
    publish,   ///< Language or catalog publication.
    observe    ///< Revision subscription.
};

/// @brief Zero-based coordinates refer to the original input, never the sorted index.
struct catalog_error
{
    static constexpr auto absent = std::string_view::npos; ///< Coordinate does not apply.
    catalog_errc code;                                     ///< Stable reason.
    catalog_operation operation;                           ///< Rejected validation step.
    std::size_t language_index = absent;                   ///< Table position.
    std::size_t message_index = absent;                    ///< Message position within the table.
    std::size_t form_index = absent;                       ///< Plural category position.
    std::size_t byte_offset = absent; ///< Byte in the selected field, possibly one past the end.
    std::size_t required_slots = 0;   ///< Required capacity for insufficient_space.
};

/// @brief Disposable caller storage, one slot per fallback key.
struct validation_slot
{
    std::uint16_t index; ///< Original position in the fallback table.
    std::uint8_t seen;   ///< Last translation table using this key.
};

/// @brief A completed check or a self-contained domain error.
using validation_result = result<void, catalog_error>;

/// @brief Check without allocating, normalizing in place, or publishing. Scratch may be
/// overwritten.
[[nodiscard]] validation_result validate_catalog(const definition& source,
                                                 std::span<validation_slot> scratch) noexcept;
} // namespace atlas::localization
