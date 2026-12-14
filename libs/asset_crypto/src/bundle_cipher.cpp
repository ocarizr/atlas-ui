/** @file @brief OpenSSL EVP adapter for package-local keys and fixed-width AEAD tags. */
#include <atlas/asset_crypto/bundle_cipher.hpp>
#include <limits>
#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/rand.h>
#include <stdexcept>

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

/// @brief Report provider and verification failures without logging inputs.
void require(bool success)
{
    if (!success)
    {
        throw std::invalid_argument("Bundle cryptography or authentication failure");
    }
}

/// @brief Adapt byte spans to EVP's character pointer ABI.
template <class Byte> auto raw(Byte* bytes)
{
    /// @brief Preserve constness when adapting the byte pointer.
    using result = std::conditional_t<std::is_const_v<Byte>, const unsigned char, unsigned char>;
    return reinterpret_cast<result*>(bytes);
}

/// @brief Encode a fixed little-endian derivation or nonce field.
void write_word(std::span<std::byte> output, std::uint64_t value)
{
    for (auto& byte : output)
    {
        byte = static_cast<std::byte>(value & 255);
        value >>= 8;
    }
}

/// @brief Bound the length passed through the EVP integer API.
int checked_size(std::size_t count)
{
    require(count <= static_cast<std::size_t>(std::numeric_limits<int>::max()));
    return static_cast<int>(count);
}
} // namespace

/// @brief Erase the buffer even when unwinding a failed operation.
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
std::string_view suite_name(suite algorithm)
{
    switch (algorithm)
    {
        case suite::none:
            return "none";
        case suite::aes_256_gcm:
            return "aes-256-gcm";
        case suite::aes_128_gcm:
            return "aes-128-gcm";
        case suite::chacha20_poly1305:
            return "chacha20-poly1305";
    }

    throw std::invalid_argument("Unsupported bundle encryption suite");
}

/// @brief Resolve the exact project configuration spelling.
suite parse_suite(std::string_view name)
{
    for (const auto algorithm :
         {suite::none, suite::aes_256_gcm, suite::aes_128_gcm, suite::chacha20_poly1305})
    {
        if (name == suite_name(algorithm))
        {
            return algorithm;
        }
    }

    throw std::invalid_argument("Unsupported bundle encryption suite");
}

/// @brief Request the package salt from OpenSSL's seeded random generator.
salt fresh_salt()
{
    salt result{};
    require(RAND_bytes(raw(result.data()), checked_size(result.size())) == 1);
    return result;
}

/// @brief Use HKDF-SHA256 and a suite-specific derivation domain.
bundle_cipher::bundle_cipher(suite algorithm, const secret& key, const salt& package_salt,
                             key_id id)
    : algorithm_{algorithm}
{
    require(supported(algorithm) && id != 0);
    const std::unique_ptr<EVP_KDF, decltype(&EVP_KDF_free)> hkdf{
        EVP_KDF_fetch(nullptr, "HKDF", nullptr), &EVP_KDF_free};
    require(bool(hkdf));
    const std::unique_ptr<EVP_KDF_CTX, decltype(&EVP_KDF_CTX_free)> context{
        EVP_KDF_CTX_new(hkdf.get()), &EVP_KDF_CTX_free};
    require(bool(context));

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
    require(EVP_KDF_derive(context.get(), raw(key_.bytes.data()), key_.bytes.size(), parameters) ==
            1);
}

/// @brief Release the package-local key through its erasing owner.
bundle_cipher::~bundle_cipher() = default;

/// @brief Protect an extent under its unique package counter.
tag bundle_cipher::seal(std::uint64_t counter, std::span<const std::byte> metadata,
                        std::span<std::byte> payload) const
{
    tag proof{};
    transform(true, counter, metadata, payload, proof);
    return proof;
}

/// @brief Erase anything written by EVP if authentication fails.
void bundle_cipher::open(std::uint64_t counter, std::span<const std::byte> metadata,
                         std::span<std::byte> payload, tag proof) const
{
    try
    {
        transform(false, counter, metadata, payload, proof);
    }
    catch (...)
    {
        if (!payload.empty())
        {
            OPENSSL_cleanse(payload.data(), payload.size());
        }

        throw;
    }
}

/// @brief Process one extent with an independent authenticated cipher context.
void bundle_cipher::transform(bool encrypt, std::uint64_t counter,
                              std::span<const std::byte> metadata, std::span<std::byte> payload,
                              tag& proof) const
{
    const std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> context{
        EVP_CIPHER_CTX_new(), &EVP_CIPHER_CTX_free};
    auto* handle = context.get();
    require(handle != nullptr);
    std::array<std::byte, 12> nonce{};
    write_word(std::span(nonce).last(8), counter);
    require(EVP_CipherInit_ex(handle, cipher(algorithm_), nullptr, raw(key_.bytes.data()),
                              raw(nonce.data()), encrypt ? 1 : 0) == 1);

    int written{};
    if (!metadata.empty())
    {
        require(EVP_CipherUpdate(handle, nullptr, &written, raw(metadata.data()),
                                 checked_size(metadata.size())) == 1);
    }

    if (!payload.empty())
    {
        require(EVP_CipherUpdate(handle, raw(payload.data()), &written, raw(payload.data()),
                                 checked_size(payload.size())) == 1 &&
                written == checked_size(payload.size()));
    }

    const auto tag_size = checked_size(proof.size());
    if (!encrypt)
    {
        require(EVP_CIPHER_CTX_ctrl(handle, EVP_CTRL_AEAD_SET_TAG, tag_size, proof.data()) == 1);
    }

    std::array<unsigned char, EVP_MAX_BLOCK_LENGTH> tail{};
    require(EVP_CipherFinal_ex(handle, tail.data(), &written) == 1 && written == 0);
    if (encrypt)
    {
        require(EVP_CIPHER_CTX_ctrl(handle, EVP_CTRL_AEAD_GET_TAG, tag_size, proof.data()) == 1);
    }
}
} // namespace atlas::asset_crypto
