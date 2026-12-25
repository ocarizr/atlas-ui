/** @file @brief Borrowed and checked build plan in canonical identity order. */
#pragma once
#include <atlas/asset_bundles/writer.hpp>
#include <map>

namespace atlas::asset_bundles::detail
{
/// @brief One logical partition and its absolute destination.
struct chunk
{
    /// @brief Logical offset within the asset.
    std::uint64_t logical;
    /// @brief Borrowed logical chunk bytes.
    std::span<const std::byte> bytes;
    /// @brief Zero-based slot in the member list.
    std::size_t member_index;
    /// @brief Absolute offset of the stored bytes.
    std::size_t offset;
    /// @brief Encoded extent in bytes.
    std::size_t stored;
    /// @brief Zero padding immediately before the extent.
    std::size_t padding;
    /// @brief One independent frame, or empty for a plain chunk.
    buffer frame;
    asset_crypto::key_id key{}; ///< Zero for the plaintext profile.
};

/// @brief Snapshot provenance paired with a single checked input.
struct entry
{
    /// @brief Validated catalog provenance.
    const assets::asset_record& record;
    /// @brief Matching bytes and placement context.
    const payload& input;
    /// @brief Logical representation schema version.
    std::uint32_t schema = 1;
    /// @brief Chunks in logical order.
    std::vector<chunk> chunks{};
};

/// @brief Physical file lengths and the ID-sorted manifest source.
struct plan
{
    /// @brief Assets in canonical identity order.
    std::map<assets::asset_id, entry> assets;
    /// @brief Exact lengths in member ID order.
    std::vector<std::size_t> lengths;
    /// @brief Whether any chunk requires the 1.1 feature flag.
    bool compressed = false;
    const encryption& protection; ///< Borrowed policy and provisioning callback for this call.

    /// @brief Validate the complete selection and preflight every physical allocation.
    explicit plan(const options& profile) : protection{profile.protection}
    {
    }

    /// @brief Only a successfully prepared plan may be serialized.
    [[nodiscard]] bundle_status prepare(const assets::catalog& snapshot,
                                        std::span<const assets::asset_ref> roots,
                                        std::span<const payload> inputs, const options& profile);
};

/// @brief Common header size in bytes.
inline constexpr std::size_t header_size = 64;

/// @brief Exact extent of the padded Base64 representation.
constexpr std::size_t encoded_size(std::size_t size)
{
    return ((size + 2) / 3) * 4;
}
} // namespace atlas::asset_bundles::detail
