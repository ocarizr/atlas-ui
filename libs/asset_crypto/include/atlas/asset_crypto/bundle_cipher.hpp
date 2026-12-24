/**
 * @file
 * @brief Portable authenticated encryption for independent bundle extents.
 */
#pragma once
#include <array>
#include <atlas/result/result.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string_view>

namespace atlas::asset_crypto
{
/// @brief Stable version-one wire suite identifiers.
// NOLINTNEXTLINE(performance-enum-size) -- Keep unknown 32-bit wire IDs intact for rejection.
enum class suite : std::uint32_t
{
    /// @brief Plaintext profile without a cipher.
    none = 0,
    /// @brief GCM with a 256-bit AES key.
    aes_256_gcm = 1,
    /// @brief GCM with a 128-bit AES key.
    aes_128_gcm = 2,
    /// @brief IETF ChaCha20 with Poly1305 authentication.
    chacha20_poly1305 = 3
};

using key_id = std::uint32_t;           ///< Nonzero, immutable project credential version.
using salt = std::array<std::byte, 32>; ///< Fresh package derivation salt.
using tag = std::array<std::byte, 16>;  ///< Complete AEAD authentication tag.
/// @brief Full authentication tag length on wire.
inline constexpr std::size_t tag_bytes = std::tuple_size_v<tag>;
/// @brief Fixed suite, key version, salt and tag trailer extent.
inline constexpr std::size_t trailer_bytes = 8 + std::tuple_size_v<salt> + tag_bytes;
/// @brief Allowance for one bounded OpenSSL cipher context in a ready job.
inline constexpr std::size_t context_budget = std::size_t{64} * 1024;

/// @brief Project-scoped input key material. Destroying it erases the owned bytes.
struct secret
{
    /// @brief Random project-scoped bytes supplied by the host.
    std::array<std::byte, 32> bytes{};
    /// @brief Start with an empty buffer for external provisioning.
    secret() = default;
    /// @brief Erase owned bytes when the last owner releases the secret.
    ~secret();
    /// @brief Require explicit ownership of sensitive bytes.
    secret(const secret&) = delete;
    /// @brief Prevent implicit duplication of sensitive bytes.
    secret& operator=(const secret&) = delete;
};

/// @brief The caller supplies keys from outside the bundle and binds this callback to the project.
using key_provider = std::function<std::shared_ptr<const secret>(key_id)>;

/// @brief Recoverable adapter failures without provider internals or credential material.
enum class cipher_error : std::uint8_t
{
    unsupported_suite,    ///< Unknown policy or a plaintext profile used for encryption.
    invalid_key_id,       ///< Credential version zero is reserved.
    allocation_failed,    ///< Storage for the package-local cipher was unavailable.
    provider_failure,     ///< A provider operation could not complete.
    invalid_size,         ///< An extent exceeds the provider's integer length limit.
    authentication_failed ///< The provider could not verify the supplied proof.
};

/// @brief Checked outcome of a bundle policy or authenticated extent operation.
template <class T> using cipher_result = atlas::result<T, cipher_error>;

/// @brief Recognize the supported authenticated wire suites.
[[nodiscard]] bool supported(suite algorithm) noexcept;
/// @brief Read the portable policy spelling of an encryption suite.
[[nodiscard]] cipher_result<suite> parse_suite(std::string_view name) noexcept;
/// @brief Format the stable policy spelling of a suite.
[[nodiscard]] cipher_result<std::string_view> suite_name(suite algorithm) noexcept;
/// @brief Obtain a fresh random derivation salt.
[[nodiscard]] cipher_result<salt> fresh_salt() noexcept;

/// @brief Immutable package-local key. Each operation creates its own EVP context.
class bundle_cipher
{
  public:
    /// @brief Derive a package-local subkey from a provisioned version.
    [[nodiscard]] static cipher_result<std::unique_ptr<bundle_cipher>>
    create(suite algorithm, const secret& key, const salt& package_salt, key_id id) noexcept;
    /// @brief Erase the owned derived key.
    ~bundle_cipher();
    /// @brief Keep each cipher object tied to one owner.
    bundle_cipher(const bundle_cipher&) = delete;
    /// @brief Prevent replacing the sensitive state through assignment.
    bundle_cipher& operator=(const bundle_cipher&) = delete;

    /// @brief Encrypt a private buffer with a counter never previously used by this derived key.
    [[nodiscard]] cipher_result<tag> seal(std::uint64_t counter,
                                          std::span<const std::byte> metadata,
                                          std::span<std::byte> payload) const noexcept;

    /// @brief Authenticate and decrypt a private buffer. Erase it on failure.
    [[nodiscard]] cipher_result<void> open(std::uint64_t counter,
                                           std::span<const std::byte> metadata,
                                           std::span<std::byte> payload, tag proof) const noexcept;

  private:
    /// @brief Only the factory may initialize a cipher before derivation.
    explicit bundle_cipher(suite algorithm) noexcept : algorithm_{algorithm}
    {
    }

    /// @brief Run one authenticated operation with private caller-owned scratch.
    [[nodiscard]] cipher_result<void> transform(bool encrypt, std::uint64_t counter,
                                                std::span<const std::byte> metadata,
                                                std::span<std::byte> payload,
                                                tag& proof) const noexcept;

    /// @brief Select the EVP implementation for each operation.
    suite algorithm_;
    /// @brief Retained package-local key material.
    secret key_;
};
} // namespace atlas::asset_crypto
