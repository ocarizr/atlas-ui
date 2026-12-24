/** @file @brief OpenSSL EVP adapter for package-local keys and fixed-width AEAD tags. */
#include <atlas/asset_crypto/bundle_cipher.hpp>
#include <new>
#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/rand.h>
#include <utility>

namespace atlas::asset_crypto
{
namespace
{
/// @brief Map portable suite IDs to their pinned EVP algorithms.
const EVP_CIPHER* cipher(suite algorithm) noexcept
{
    switch (algorithm)
    {
        case suite::aes_256_gcm:
            return EVP_aes_256_gcm();
        case suite::aes_128_gcm:
            return EVP_aes_128_gcm();
        case suite::chacha20_poly1305:
            return EVP_chacha20_poly1305();
        case suite::none:
            break;
    }

    return nullptr;
}

/// @brief Adapt byte spans to EVP's character pointer ABI.
template <class Byte> auto raw(Byte* bytes) noexcept
{
    /// @brief Preserve constness when adapting the byte pointer.
    using result = std::conditional_t<std::is_const_v<Byte>, const unsigned char, unsigned char>;
    return reinterpret_cast<result*>(bytes);
}

/// @brief Encode a fixed little-endian derivation or nonce field.
void write_word(std::span<std::byte> output, std::uint64_t value) noexcept
{
    for (auto& byte : output)
    {
        byte = static_cast<std::byte>(value & 255);
        value >>= 8;
    }
}

/// @brief Canonical policy spellings, including the plaintext profile.
constexpr std::array policy_names{
    std::pair{suite::none, std::string_view{"none"}},
    std::pair{suite::aes_256_gcm, std::string_view{"aes-256-gcm"}},
    std::pair{suite::aes_128_gcm, std::string_view{"aes-128-gcm"}},
    std::pair{suite::chacha20_poly1305, std::string_view{"chacha20-poly1305"}}};
} // namespace

/// @brief Erase the buffer on every exit, including failed derivation.
secret::~secret()
{
    OPENSSL_cleanse(bytes.data(), bytes.size());
}

/// @brief Recognize stable wire suite IDs that this provider handles.
bool supported(suite algorithm) noexcept
{
    return cipher(algorithm) != nullptr;
}

/// @brief Return the canonical project configuration value.
cipher_result<std::string_view> suite_name(suite algorithm) noexcept
{
    for (const auto& [id, name] : policy_names)
    {
        if (algorithm == id)
        {
            return cipher_result<std::string_view>::success(name);
        }
    }

    return cipher_result<std::string_view>::failure(cipher_error::unsupported_suite);
}

/// @brief Resolve the exact project configuration spelling.
cipher_result<suite> parse_suite(std::string_view name) noexcept
{
    for (const auto& [id, spelling] : policy_names)
    {
        if (name == spelling)
        {
            return cipher_result<suite>::success(id);
        }
    }

    return cipher_result<suite>::failure(cipher_error::unsupported_suite);
}

/// @brief Request the package salt from OpenSSL's seeded random generator.
cipher_result<salt> fresh_salt() noexcept
{
    salt bytes{};
    if (RAND_bytes(raw(bytes.data()), static_cast<int>(bytes.size())) != 1)
    {
        return cipher_result<salt>::failure(cipher_error::provider_failure);
    }

    return cipher_result<salt>::success(bytes);
}

/// @brief Use HKDF-SHA256 and a suite-specific derivation domain.
cipher_result<std::unique_ptr<bundle_cipher>> bundle_cipher::create(suite algorithm,
                                                                    const secret& key,
                                                                    const salt& package_salt,
                                                                    key_id id) noexcept
{
    /// @brief Only a fully derived key may leave the factory.
    using outcome = cipher_result<std::unique_ptr<bundle_cipher>>;
    if (!supported(algorithm))
    {
        return outcome::failure(cipher_error::unsupported_suite);
    }

    if (!id)
    {
        return outcome::failure(cipher_error::invalid_key_id);
    }

    const std::unique_ptr<EVP_KDF, decltype(&EVP_KDF_free)> hkdf{
        EVP_KDF_fetch(nullptr, "HKDF", nullptr), &EVP_KDF_free};
    if (!hkdf)
    {
        return outcome::failure(cipher_error::provider_failure);
    }

    const std::unique_ptr<EVP_KDF_CTX, decltype(&EVP_KDF_CTX_free)> context{
        EVP_KDF_CTX_new(hkdf.get()), &EVP_KDF_CTX_free};
    if (!context)
    {
        return outcome::failure(cipher_error::provider_failure);
    }

    constexpr std::string_view domain = "ATLAS-BUNDLE-1.2";
    std::array<std::byte, domain.size() + 8> info{};
    for (std::size_t index = 0; index < domain.size(); ++index)
    {
        info[index] = static_cast<std::byte>(domain[index]);
    }

    write_word(std::span(info).subspan(domain.size(), 4), static_cast<std::uint32_t>(algorithm));
    write_word(std::span(info).last(4), id);
    auto salt_copy = package_salt;
    char digest[] = "SHA256";
    const OSSL_PARAM parameters[] = {
        OSSL_PARAM_construct_utf8_string(OSSL_KDF_PARAM_DIGEST, digest, 0),
        OSSL_PARAM_construct_octet_string(
            OSSL_KDF_PARAM_KEY, const_cast<std::byte*>(key.bytes.data()), key.bytes.size()),
        OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SALT, salt_copy.data(), salt_copy.size()),
        OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_INFO, info.data(), info.size()),
        OSSL_PARAM_construct_end()};
    std::unique_ptr<bundle_cipher> derived{new (std::nothrow) bundle_cipher{algorithm}};
    if (!derived)
    {
        return outcome::failure(cipher_error::allocation_failed);
    }

    auto& bytes = derived->key_.bytes;
    if (EVP_KDF_derive(context.get(), raw(bytes.data()), bytes.size(), parameters) != 1)
    {
        return outcome::failure(cipher_error::provider_failure);
    }

    return outcome::success(std::move(derived));
}

/// @brief Release the package-local key through its erasing owner.
bundle_cipher::~bundle_cipher() = default;

/// @brief Protect an extent under its unique package counter.
cipher_result<tag> bundle_cipher::seal(std::uint64_t counter, std::span<const std::byte> metadata,
                                       std::span<std::byte> payload) const noexcept
{
    tag proof{};
    const auto sealed = transform(true, counter, metadata, payload, proof);
    if (const auto* error = sealed.error_if())
    {
        return cipher_result<tag>::failure(*error);
    }

    return cipher_result<tag>::success(proof);
}

/// @brief Erase anything written by EVP if authentication fails.
cipher_result<void> bundle_cipher::open(std::uint64_t counter, std::span<const std::byte> metadata,
                                        std::span<std::byte> payload, tag proof) const noexcept
{
    auto opened = transform(false, counter, metadata, payload, proof);
    if (!opened.has_value() && !payload.empty())
    {
        OPENSSL_cleanse(payload.data(), payload.size());
    }

    return opened;
}

/// @brief Process one extent with an independent authenticated cipher context.
cipher_result<void> bundle_cipher::transform(bool encrypt, std::uint64_t counter,
                                             std::span<const std::byte> metadata,
                                             std::span<std::byte> payload,
                                             tag& proof) const noexcept
{
    /// @brief In-place operations return status without copying payloads.
    using outcome = cipher_result<void>;
    if (!std::in_range<int>(metadata.size()) || !std::in_range<int>(payload.size()))
    {
        return outcome::failure(cipher_error::invalid_size);
    }

    const std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> context{
        EVP_CIPHER_CTX_new(), &EVP_CIPHER_CTX_free};
    auto* handle = context.get();
    std::array<std::byte, 12> nonce{};
    write_word(std::span(nonce).last(8), counter);
    if (!handle || EVP_CipherInit_ex(handle, cipher(algorithm_), nullptr, raw(key_.bytes.data()),
                                     raw(nonce.data()), encrypt ? 1 : 0) != 1)
    {
        return outcome::failure(cipher_error::provider_failure);
    }

    int written{};
    if (!metadata.empty() && EVP_CipherUpdate(handle, nullptr, &written, raw(metadata.data()),
                                              static_cast<int>(metadata.size())) != 1)
    {
        return outcome::failure(cipher_error::provider_failure);
    }

    const auto length = static_cast<int>(payload.size());
    if (!payload.empty() && (EVP_CipherUpdate(handle, raw(payload.data()), &written,
                                              raw(payload.data()), length) != 1 ||
                             written != length))
    {
        return outcome::failure(cipher_error::provider_failure);
    }

    const auto tag_size = static_cast<int>(proof.size());
    if (!encrypt && EVP_CIPHER_CTX_ctrl(handle, EVP_CTRL_AEAD_SET_TAG, tag_size, proof.data()) != 1)
    {
        return outcome::failure(cipher_error::provider_failure);
    }

    std::array<unsigned char, EVP_MAX_BLOCK_LENGTH> tail{};
    if (EVP_CipherFinal_ex(handle, tail.data(), &written) != 1)
    {
        return outcome::failure(encrypt ? cipher_error::provider_failure
                                        : cipher_error::authentication_failed);
    }

    if (written != 0 || (encrypt && EVP_CIPHER_CTX_ctrl(handle, EVP_CTRL_AEAD_GET_TAG, tag_size,
                                                        proof.data()) != 1))
    {
        return outcome::failure(cipher_error::provider_failure);
    }

    return outcome::success();
}
} // namespace atlas::asset_crypto
