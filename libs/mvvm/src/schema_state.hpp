/** @file @brief Immutable schema layout and shared scalar/name validation. */
#pragma once
#include <array>
#include <atlas/mvvm/schema.hpp>
#include <stdexcept>

namespace atlas::mvvm::detail
{
/// @brief Immutable copied metadata plus offsets into per-type instance arrays.
struct schema_data
{
    std::vector<std::pair<std::string, std::uint32_t>> collections; ///< Sorted collection names.
    std::vector<std::vector<std::pair<std::string, std::uint32_t>>>
        item_fields;   ///< Sorted field names.
    definition source; ///< Editor/generated metadata copy.
    std::size_t max_arguments =
        0;                ///< Actual largest signal, avoiding unused per-instance scratch capacity.
    schema_limits limits; ///< Validation policy retained for runtime values.
    std::uint64_t id;     ///< Unique in-process generation.
    std::vector<std::uint32_t> offsets;  ///< Field index to typed column offset.
    std::array<std::size_t, 4> counts{}; ///< Typed array sizes.
    std::vector<std::pair<std::string, std::uint32_t>> fields, actions,
        events; ///< Sorted name indexes.
};

/// @brief Restore an owner-only operation flag during exception unwinding.
struct flag_guard
{
    bool& flag; ///< Borrowed guard state.

    explicit flag_guard(bool& state) : flag(state)
    {
        flag = true;
    } ///< Enter the guarded operation.

    ~flag_guard()
    {
        flag = false;
    } ///< Always release the operation guard.
};

using rejection = std::optional<schema_error>; ///< First failed schema invariant, if any.
[[nodiscard]] rejection check_collection(const collection_definition& source,
                                         schema_limits limits); ///< Validate item defaults.
[[nodiscard]] std::optional<std::uint64_t> try_next_identity() noexcept; ///< No wraparound.
[[nodiscard]] rejection check_name(std::string_view name) noexcept;      ///< Validate identifier.
[[nodiscard]] rejection check_value(const value& data,
                                    std::size_t max_text) noexcept; ///< Validate scalar.
[[noreturn]] void reject_value(schema_errc code);      ///< Preserve legacy scalar diagnostics.
[[noreturn]] void reject_collection(schema_errc code); ///< Preserve legacy collection diagnostics.
std::uint64_t next_identity();                         ///< Legacy runtime identity allocator.
void validate_value(const value& data, std::size_t max_text); ///< Validate runtime arguments.
} // namespace atlas::mvvm::detail
