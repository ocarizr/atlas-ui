/** @file @brief Bounded offline reads and immutable content generation publication. */
#pragma once
#include <atlas/asset_bundles/writer.hpp>
#include <filesystem>

namespace atlas::content_tools
{
inline constexpr auto max_catalog_bytes = std::size_t{8} * 1024 * 1024;   ///< Catalog XML ceiling.
inline constexpr auto max_payload_bytes = std::size_t{192} * 1024 * 1024; ///< Logical byte budget.
inline constexpr auto cooked_catalog_name = "catalog_v1.xml"; ///< Cooked directory format.
inline constexpr auto manifest_name = "manifest.atlas";       ///< Runtime bundle entry point.

/// @brief Borrow a file name and its validated contents until publication finishes.
struct generation_file
{
    std::string name;                 ///< One portable path component.
    std::span<const std::byte> bytes; ///< Exact generated contents.
};

/// @brief Treat a complete buffer as UTF-8 text for parsers.
[[nodiscard]] std::string_view as_text(std::span<const std::byte> bytes);
/// @brief Generate a stable portable payload filename from the project's unique asset ordinal.
[[nodiscard]] std::string payload_name(assets::asset_id id);
/// @brief Determine the representation prescribed by the cooked directory version.
[[nodiscard]] asset_bundles::representation cooked_form(assets::asset_type type);
/// @brief Read a regular generation member within its authorized directory and byte budget.
[[nodiscard]] asset_bundles::buffer read_file(const std::filesystem::path& directory,
                                              const std::filesystem::path& name, std::size_t limit);
/// @brief Publish together at a fresh destination or accept an exact existing generation.
void publish(const std::filesystem::path& destination, std::span<const generation_file> files);
} // namespace atlas::content_tools
