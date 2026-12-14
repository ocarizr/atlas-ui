/** @file @brief Offline package encryption and verification with one derived key per version. */
#pragma once
#include <atlas/asset_bundles/writer.hpp>

namespace atlas::asset_bundles::detail
{
/// @brief The canonical padded Base64 alphabet.
inline constexpr std::string_view base64_alphabet =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/// @brief Own derived keys for exactly one checked build or verification.
class package_protection
{
  public:
    /// @brief Prepare a fresh encrypted generation.
    explicit package_protection(const encryption& profile);
    /// @brief Prepare to verify an existing generation with its recorded salt.
    package_protection(const encryption& profile, std::span<const std::byte> manifest);

    /// @brief Return whether this package declares an encryption suite.
    [[nodiscard]] bool enabled() const noexcept;
    /// @brief Protect the exact prepared extent and append the authentication tag.
    [[nodiscard]] buffer seal(std::span<const std::byte> source, asset_crypto::key_id id,
                              std::uint64_t counter);
    /// @brief Compare one authenticated, decoded extent against trusted build input.
    void verify(std::span<const std::byte> stored, std::span<const std::byte> expected,
                asset_crypto::key_id id, std::uint64_t counter);
    /// @brief Append the tag authenticating the complete manifest prefix.
    void sign(buffer& manifest);
    /// @brief Authenticate the manifest and expose the prefix used for comparison.
    [[nodiscard]] std::span<const std::byte> authenticate(std::span<const std::byte> manifest);

    asset_crypto::salt salt{}; ///< Public derivation input serialized in the manifest footer.

  private:
    /// @brief Return a derived key retained only for this build transaction.
    const asset_crypto::bundle_cipher& cipher(asset_crypto::key_id id);

    /// @brief Validated project policy that outlives this transaction.
    const encryption& profile_;
    /// @brief One immutable package-local key per used version.
    std::map<asset_crypto::key_id, std::unique_ptr<asset_crypto::bundle_cipher>> keys_;
};
} // namespace atlas::asset_bundles::detail
