/**
 * @file
 * @brief Offline package construction from one catalog snapshot.
 */
#pragma once
#include <atlas/asset_crypto/bundle_cipher.hpp>
#include <atlas/assets/catalog.hpp>
#include <atlas/result/result.hpp>
#include <cstddef>
#include <map>
#include <span>

namespace atlas::asset_bundles
{
using buffer = std::vector<std::byte>; ///< Owned binary output.
/// @brief Select original bytes or the type's validated prepared envelope.
enum class representation : std::uint8_t
{
    original, ///< Unmodified logical source.
    prepared  ///< Validated typed binary envelope.
};

/// @brief One borrowed generation in the exact root closure, stable throughout the call.
struct payload
{
    assets::asset_ref source;                       ///< Typed catalog identity.
    std::uint64_t revision;                         ///< Expected authored revision.
    std::span<const std::byte> bytes;               ///< Original or prepared logical bytes.
    std::string_view context{};                     ///< Placement key, compared bytewise.
    representation form = representation::original; ///< Stored representation before encoding.
};

/// @brief Optional lossless storage profiles.
enum class compression : std::uint8_t
{
    none, ///< Plain Base64 chunks.
    zstd  ///< Store beneficial Zstandard frames before Base64 encoding.
};

/// @brief Project policy. Key bytes are provided separately for each immutable credential ID.
struct encryption
{
    /// @brief Suite shared by this package's index and payloads.
    asset_crypto::suite algorithm = asset_crypto::suite::none;
    /// @brief Credential version used for the manifest and unmatched assets.
    asset_crypto::key_id default_key{};
    /// @brief Credential overrides keyed by authored asset type.
    std::map<assets::asset_type, asset_crypto::key_id> type_keys{};
    /// @brief External lookup owned by the host.
    asset_crypto::key_provider keys{};
};

/// @brief Physical placement limits including headers and padding.
struct options
{
    std::uint64_t chunk_bytes = 65536;     ///< Logical bytes per full chunk.
    std::uint64_t member_bytes = 67108864; ///< Maximum encoded member length.
    compression codec = compression::none; ///< Optional compression before storage encoding.
    encryption protection{};               ///< Optional authenticated encryption.
};

/// @brief One relocatable member.
struct member
{
    std::string name;                               ///< Portable filename.
    buffer bytes;                                   ///< Header and encoded payload.
    bool operator==(const member&) const = default; ///< Exact physical equality.
};

/// @brief Complete value owned by the caller after successful validation.
struct package
{
    buffer manifest;                                 ///< Single binary route index.
    std::vector<member> members;                     ///< Files ordered by member ID.
    bool operator==(const package&) const = default; ///< Exact build equality.
};

/// @brief First boundary that refused a private package transaction.
enum class bundle_errc : std::uint8_t
{
    selection,   ///< Roots or input records do not match the snapshot.
    payload,     ///< An extent, dependency or prepared representation is invalid.
    placement,   ///< The requested layout or output budget cannot be satisfied.
    protection,  ///< Encryption setup or authenticated processing failed.
    verification ///< Candidate bytes differ from the canonical build.
};

/// @brief Stable category and diagnostic backed by a string literal.
struct bundle_error
{
    bundle_errc code;         ///< Machine-readable failure.
    std::string_view message; ///< No credentials or payload data.
};

/// @brief A failed operation never transfers a partially built package.
template <class T> using bundle_result = atlas::result<T, bundle_error>;
/// @brief Input and output checks only report failure information.
using bundle_status = bundle_result<void>;

/// @brief Validate the selected payloads and placement without allocating bundle members.
[[nodiscard]] bundle_status validate_inputs(const assets::catalog& snapshot,
                                            std::span<const assets::asset_ref> roots,
                                            std::span<const payload> inputs,
                                            const options& profile = {});

/// @brief Construct privately and validate before returning.
[[nodiscard]] bundle_result<package> write(const assets::catalog& snapshot,
                                           std::span<const assets::asset_ref> roots,
                                           std::span<const payload> inputs,
                                           const options& profile = {});
/// @brief Verify exact canonical output against trusted build inputs without trusting file fields.
[[nodiscard]] bundle_status validate(const package& candidate, const assets::catalog& snapshot,
                                     std::span<const assets::asset_ref> roots,
                                     std::span<const payload> inputs, const options& profile = {});
} // namespace atlas::asset_bundles
