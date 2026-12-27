/** @file @brief Checked bundle routing shared by mount and read execution. */
#pragma once
#include <atlas/streaming/catalog_streamer.hpp>
#include <map>

namespace atlas::streaming::detail
{
/// @brief Budget for the pinned Zstandard one-shot decoder context.
inline constexpr std::size_t zstd_context_budget = std::size_t{256} * 1024;

/// @brief One verified manifest extent; the stored transfer also covers preceding alignment bytes.
struct bundle_chunk
{
    std::uint64_t logical_offset; ///< Absolute logical offset within the asset.
    std::size_t logical_size;     ///< Full decoded extent.
    std::uint64_t member;         ///< One-based member identity.
    std::uint64_t stored_offset;  ///< Absolute physical offset of the encoded bytes.
    std::size_t stored_size;      ///< Full encoded extent.
    std::uint64_t check;          ///< FNV-1a over encoded bytes.
    std::size_t padding{};        ///< Zero bytes between the preceding extent and this chunk.
    std::size_t frame_size{};     ///< Exact Zstandard frame extent, zero for plain chunks.
    std::shared_ptr<const asset_crypto::bundle_cipher> cipher{}; ///< Derived package key.
    std::uint64_t counter{}; ///< Canonical chunk index plus one.

    /// @brief Peak charged bytes while processing this chunk, including the native transfer.
    [[nodiscard]] std::size_t temporary_size() const noexcept
    {
        const auto decoded = frame_size ? frame_size + logical_size + zstd_context_budget : 0;
        const auto encrypted = cipher ? asset_crypto::tag_bytes + asset_crypto::context_budget +
                                            (frame_size ? 0 : logical_size)
                                      : 0;
        return stored_size + padding + decoded + encrypted;
    }
};

/// @brief Validated index entry into the immutable chunk table.
struct bundle_route
{
    std::size_t first_chunk;       ///< Index into the package chunk table.
    std::size_t chunk_count;       ///< Number of contiguous logical chunks.
    std::uint32_t prepared_schema; ///< Zero for original data or the prepared schema version.
};

/// @brief Private candidate that can be installed only after all member headers validate.
struct bundle_package
{
    /// @brief Own checked metadata before registering its physical member sources.
    bundle_package(assets::catalog metadata, std::map<assets::asset_id, bundle_route> entries,
                   std::vector<bundle_chunk> parts);
    bundle_package(bundle_package&&) noexcept(false) = default; ///< Transfer candidate ownership.

    assets::catalog catalog; ///< Shared typed metadata and graph validation.
    std::map<assets::asset_id, bundle_route> routes; ///< Every typed asset, including empty assets.
    std::vector<bundle_chunk> chunks;                ///< Immutable logical order.
    asset_catalog sources;                           ///< Captured member file generations.
};

/// @brief Canonical wire name and internal backing key for a member.
std::string member_name(std::uint64_t member);
/// @brief Continue FNV-1a over separate regions, allowing a check field to be skipped.
std::uint64_t bundle_check(std::span<const std::uint8_t> bytes,
                           std::uint64_t state = 14695981039346656037ULL) noexcept;
/// @brief Acquire the manifest and headers through the existing exact file reader.
std::optional<bundle_package> load_bundle_package(std::string_view& error, jobs::job_system& jobs,
                                                  const bundle_mount& mount, streamer_limits limits,
                                                  const diagnostics::services& sinks);
} // namespace atlas::streaming::detail
