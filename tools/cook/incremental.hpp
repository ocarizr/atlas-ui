/** @file @brief Content-addressed reuse from an immutable cooked generation. */
#pragma once
#include "../content/generation.hpp"
#include <atlas/streaming/catalog_streamer.hpp>
#include <map>
#include <optional>

namespace atlas::content_tools
{
inline constexpr auto cook_index_name = "cook_index_v1.txt"; ///< Optional local reuse index.

/// @brief Check captured inputs and cached payloads before reusing them in a new cook.
class incremental_cook
{
  public:
    /// @brief Derive stable input keys and load any compatible prior index.
    incremental_cook(const assets::catalog& catalog, const streaming::storage_mount& captured,
                     const std::filesystem::path& previous);

    /// @brief Input fingerprints must be complete before publishing a reuse index.
    [[nodiscard]] bool valid() const noexcept
    {
        return inputs_.size() == records_.size();
    }

    /// @brief Return verified prepared bytes within the caller's remaining budget.
    [[nodiscard]] std::optional<asset_bundles::buffer> reuse(assets::asset_ref ref,
                                                             std::size_t limit);
    /// @brief Index a freshly cooked payload for the next generation.
    [[nodiscard]] bool remember(assets::asset_ref ref, std::span<const std::byte> bytes);

    /// @brief Return the deterministic index in catalog order.
    [[nodiscard]] const std::string& index_text() const noexcept
    {
        return written_;
    }

    /// @brief Return the number of assets whose cooker was skipped.
    [[nodiscard]] std::size_t hits() const noexcept
    {
        return hits_;
    }

  private:
    /// @brief Verified when both the current input key and the payload digest match.
    struct cache_entry
    {
        std::string input;   ///< Source, importer and dependency key.
        std::string payload; ///< SHA-256 of the cooked payload.
    };

    /// @brief Serialize one verified entry using its current source identity.
    [[nodiscard]] bool append(std::size_t index, std::string_view payload);

    const std::vector<assets::asset_record>& records_;               ///< Stable catalog order.
    std::vector<std::string> inputs_;                                ///< Transitive input keys.
    std::filesystem::path previous_;                                 ///< Canonical prior directory.
    std::map<std::string, cache_entry, std::less<>> previous_index_; ///< Bounded prior index.
    std::string written_;                                            ///< New generation index.
    std::size_t hits_{}; ///< Successfully reused entries.
};
} // namespace atlas::content_tools
