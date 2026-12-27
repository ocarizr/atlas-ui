/** @file @brief Offline package encryption and verification with one derived key per version. */
#pragma once
#include <atlas/asset_bundles/writer.hpp>

namespace atlas::asset_bundles::detail
{
/// @brief The canonical padded Base64 alphabet.
inline constexpr std::string_view base64_alphabet =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/// @brief Bind the key selector and the one-based manifest counter to the same chunk.
struct chunk_identity
{
    asset_crypto::key_id key; ///< Selected by the validated placement plan.
    std::uint64_t counter;    ///< Position in the canonical chunk table.
};

/// @brief Own derived keys for exactly one checked build or verification.
class package_protection
{
  public:
    /// @brief Prepare a fresh encrypted generation.
    explicit package_protection(const encryption& profile) : profile_{profile}
    {
    }

    /// @brief Create a fresh salt and resolve the manifest credential.
    [[nodiscard]] bundle_status initialize();
    /// @brief Prepare to verify an existing generation with its recorded salt.
    [[nodiscard]] bundle_status initialize(std::span<const std::byte> manifest);

    /// @brief Return whether this package declares an encryption suite.
    [[nodiscard]] bool enabled() const noexcept;
    /// @brief Protect the exact prepared extent and append the authentication tag.
    [[nodiscard]] bundle_result<buffer> seal(std::span<const std::byte> source,
                                             chunk_identity identity);
    /// @brief Compare one authenticated, decoded extent against trusted build input.
    [[nodiscard]] bundle_status verify(std::span<const std::byte> stored,
                                       std::span<const std::byte> expected,
                                       chunk_identity identity);
    /// @brief Append the tag authenticating the complete manifest prefix.
    [[nodiscard]] bundle_status sign(buffer& manifest);
    /// @brief Authenticate the manifest before comparing the canonical prefix.
    [[nodiscard]] bundle_status authenticate(std::span<const std::byte> manifest);

    asset_crypto::salt salt{}; ///< Public derivation input serialized in the manifest footer.

  private:
    /// @brief Return a derived key retained only for this build transaction.
    [[nodiscard]] const asset_crypto::bundle_cipher* cipher(asset_crypto::key_id id);

    /// @brief Validated project policy that outlives this transaction.
    const encryption& profile_;
    /// @brief One immutable package-local key per used version.
    std::map<asset_crypto::key_id, std::unique_ptr<asset_crypto::bundle_cipher>> keys_;
};
} // namespace atlas::asset_bundles::detail
