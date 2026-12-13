/** @file @brief Borrowed and checked build plan in canonical identity order. */
#pragma once
#include <atlas/asset_bundles/writer.hpp>
#include <map>
#include <stdexcept>

namespace atlas::asset_bundles::detail
{
/// @brief Reject a violated wire or build invariant.
inline void require(bool condition, const char* message)
{
    if (!condition)
    {
        throw std::invalid_argument(message);
    }
}

/// @brief One logical partition and its absolute destination.
struct chunk
{
    std::uint64_t logical;
    std::span<const std::byte> bytes;
    std::size_t member_index;
    std::size_t offset;
    std::size_t stored;
    std::size_t padding;
};

/// @brief Snapshot provenance paired with a single checked input.
struct entry
{
    const assets::asset_record& record;
    const payload& input;
    std::uint32_t schema = 1;
    std::vector<chunk> chunks{};
};

/// @brief Physical file lengths and the ID-sorted manifest source.
struct plan
{
    std::map<assets::asset_id, entry> assets;
    std::vector<std::size_t> lengths;
    /// @brief Validate the complete selection and preflight every physical allocation.
    plan(const assets::catalog& snapshot, std::span<const assets::asset_ref> roots,
         std::span<const payload> inputs, options profile);
};

/// @brief Common header size in bytes.
inline constexpr std::size_t header_size = 64;
} // namespace atlas::asset_bundles::detail
