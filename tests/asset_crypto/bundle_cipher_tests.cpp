/** @file @brief Authentication and package-key derivation across supported suites. */
#include <atlas/asset_crypto/bundle_cipher.hpp>
#include <gtest/gtest.h>
#include <limits>
#include <utility>

namespace atlas::asset_crypto
{
static_assert(noexcept(parse_suite({})));
static_assert(noexcept(suite_name(suite::none)));
static_assert(noexcept(fresh_salt()));
static_assert(noexcept(bundle_cipher::create(suite::aes_256_gcm, std::declval<const secret&>(),
                                             std::declval<const salt&>(), 1)));
static_assert(noexcept(std::declval<const bundle_cipher&>().seal(1, {}, {})));
static_assert(noexcept(std::declval<const bundle_cipher&>().open(1, {}, {}, {})));

/// @brief Check a typed failure without borrowing from a temporary result.
template <class T> void expect_error(const cipher_result<T>& outcome, cipher_error expected)
{
    ASSERT_NE(outcome.error_if(), nullptr);
    EXPECT_EQ(*outcome.error_if(), expected);
}

/// @brief Canonical policy names include the plaintext profile.
struct suite_case
{
    suite algorithm;       ///< Stable wire identifier.
    std::string_view name; ///< Exact policy spelling.
};

/// @brief Check both directions of the policy mapping.
class suite_name_test : public testing::TestWithParam<suite_case>
{
};

/// @brief Verify the canonical names independently of the parser.
TEST_P(suite_name_test, maps_policy_to_wire_identifier)
{
    const auto [algorithm, name] = GetParam();
    const auto parsed = parse_suite(name);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(*parsed.value_if(), algorithm);
    const auto formatted = suite_name(algorithm);
    ASSERT_TRUE(formatted.has_value());
    EXPECT_EQ(*formatted.value_if(), name);
}

INSTANTIATE_TEST_SUITE_P(
    policy, suite_name_test,
    testing::Values(suite_case{suite::none, "none"}, suite_case{suite::aes_256_gcm, "aes-256-gcm"},
                    suite_case{suite::aes_128_gcm, "aes-128-gcm"},
                    suite_case{suite::chacha20_poly1305, "chacha20-poly1305"}));

/// @brief Reject unrecognized policy text and wire identifiers.
TEST(bundle_cipher_policy, rejects_unknown_suites)
{
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) -- Deliberate unknown wire ID.
    constexpr auto unknown = static_cast<suite>(std::numeric_limits<std::uint32_t>::max());
    expect_error(parse_suite("AES-256-GCM"), cipher_error::unsupported_suite);
    expect_error(suite_name(unknown), cipher_error::unsupported_suite);
    expect_error(bundle_cipher::create(unknown, secret{}, salt{}, 1),
                 cipher_error::unsupported_suite);
}

/// @brief Plaintext policy has no authenticated cipher.
TEST(bundle_cipher_policy, rejects_plaintext_cipher)
{
    expect_error(bundle_cipher::create(suite::none, secret{}, salt{}, 1),
                 cipher_error::unsupported_suite);
}

/// @brief Exercise the same authentication contract against every configured suite.
class bundle_cipher_test : public testing::TestWithParam<suite>
{
};

/// @brief Credential version zero is reserved.
TEST_P(bundle_cipher_test, rejects_zero_key_id)
{
    expect_error(bundle_cipher::create(GetParam(), secret{}, salt{}, 0),
                 cipher_error::invalid_key_id);
}

/// @brief Empty extents require a valid proof even at the upper counter boundary.
TEST_P(bundle_cipher_test, authenticates_empty_extent)
{
    const auto package_salt = fresh_salt();
    ASSERT_TRUE(package_salt.has_value());
    const auto created = bundle_cipher::create(GetParam(), secret{}, *package_salt.value_if(),
                                               std::numeric_limits<key_id>::max());
    ASSERT_TRUE(created.has_value());
    ASSERT_NE(*created.value_if(), nullptr);
    const auto& cipher = **created.value_if();
    constexpr auto counter = std::numeric_limits<std::uint64_t>::max();
    const auto sealed = cipher.seal(counter, {}, {});
    ASSERT_TRUE(sealed.has_value());
    auto proof = *sealed.value_if();
    EXPECT_TRUE(cipher.open(counter, {}, {}, proof).has_value());
    proof.front() ^= std::byte{1};
    expect_error(cipher.open(counter, {}, {}, proof), cipher_error::authentication_failed);
}

/// @brief Verify ciphertext, metadata and nonce authentication and failure erasure.
TEST_P(bundle_cipher_test, authenticates_bytes_and_associated_data)
{
    const auto created = bundle_cipher::create(GetParam(), secret{}, salt{}, 1);
    ASSERT_TRUE(created.has_value());
    ASSERT_NE(*created.value_if(), nullptr);
    const auto& cipher = **created.value_if();
    std::array payload{std::byte{42}, std::byte{76}};
    const auto original = payload;
    const std::array metadata{std::byte{7}};
    const auto sealed = cipher.seal(1, metadata, payload);
    ASSERT_TRUE(sealed.has_value());
    const auto& proof = *sealed.value_if();
    EXPECT_NE(payload, original);

    const auto expect_erasure = [&](std::uint64_t counter, auto associated_data, auto damaged)
    {
        expect_error(cipher.open(counter, associated_data, damaged, proof),
                     cipher_error::authentication_failed);
        EXPECT_EQ(damaged, (std::array<std::byte, 2>{}));
    };
    expect_erasure(2, metadata, payload);
    expect_erasure(1, std::array{std::byte{8}}, payload);
    auto modified = payload;
    modified.front() ^= std::byte{1};
    expect_erasure(1, metadata, modified);

    ASSERT_TRUE(cipher.open(1, metadata, payload, proof).has_value());
    EXPECT_EQ(payload, original);
}

INSTANTIATE_TEST_SUITE_P(supported, bundle_cipher_test,
                         testing::Values(suite::aes_256_gcm, suite::aes_128_gcm,
                                         suite::chacha20_poly1305));
} // namespace atlas::asset_crypto
