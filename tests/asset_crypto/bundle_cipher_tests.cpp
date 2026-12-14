/** @file @brief Authentication and package-key derivation across supported suites. */
#include <atlas/asset_crypto/bundle_cipher.hpp>
#include <gtest/gtest.h>
#include <stdexcept>

namespace atlas::asset_crypto
{
/// @brief Exercise the same authentication contract against every configured suite.
class bundle_cipher_test : public testing::TestWithParam<suite>
{
};

/// @brief Verify ciphertext, metadata and nonce authentication and failure erasure.
TEST_P(bundle_cipher_test, authenticates_bytes_and_associated_data)
{
    const secret key{};
    const salt package_salt{};
    const bundle_cipher cipher{GetParam(), key, package_salt, 1};
    std::array payload{std::byte{42}, std::byte{76}};
    const auto original = payload;
    const std::array metadata{std::byte{7}};
    const auto proof = cipher.seal(1, metadata, payload);
    EXPECT_NE(payload, original);

    auto damaged = payload;
    EXPECT_THROW(cipher.open(2, metadata, damaged, proof), std::invalid_argument);
    EXPECT_EQ(damaged, (std::array<std::byte, 2>{}));
    damaged = payload;
    const std::array different{std::byte{8}};
    EXPECT_THROW(cipher.open(1, different, damaged, proof), std::invalid_argument);

    cipher.open(1, metadata, payload, proof);
    EXPECT_EQ(payload, original);
}

INSTANTIATE_TEST_SUITE_P(supported, bundle_cipher_test,
                         testing::Values(suite::aes_256_gcm, suite::aes_128_gcm,
                                         suite::chacha20_poly1305));
} // namespace atlas::asset_crypto
