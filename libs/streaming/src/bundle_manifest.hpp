/** @file @brief Manifest and member header validation over acquired bytes. */
#pragma once
#include "bundle_routes.hpp"

namespace atlas::streaming::detail
{
inline constexpr std::size_t bundle_header_bytes = 64;    ///< Fixed member header size.
inline constexpr std::size_t manifest_header_bytes = 168; ///< Fixed manifest header size.
inline constexpr std::size_t manifest_byte_limit = std::size_t{8} * 1024 * 1024; ///< Wire ceiling.

/// @brief One declared member with its exact physical extent and integrity check.
struct bundle_member
{
    std::uint64_t size;  ///< Complete file length.
    std::uint64_t check; ///< FNV-1a over the member header.
};

/// @brief Complete checked manifest with member generations still to be acquired.
struct bundle_index
{
    bundle_package package;             ///< Validated routes and typed metadata.
    std::uint64_t identity;             ///< Wire package ID shared by all files.
    std::vector<bundle_member> members; ///< Ordered by one-based member ID.
    std::uint64_t features;             ///< Exact required flags shared by all files.
};

/// @brief Reject incompatible, damaged or noncanonical bundle metadata.
std::optional<bundle_index> parse_manifest(std::string_view& error,
                                           std::span<const std::uint8_t> bytes,
                                           std::size_t temporary_limit, const bundle_mount& mount);
/// @brief Require exact framing and package/member identity for a pinned member generation.
bool validate_member(std::string_view& error, std::span<const std::uint8_t> header,
                     const bundle_index& index, std::size_t member_slot);
} // namespace atlas::streaming::detail
