/** @file @brief Public bundle settings policy tests. */
#include <atlas/application/bundle_settings.hpp>
#include <gtest/gtest.h>

namespace atlas::application
{
/// @brief Check strict public policy syntax and a round trip without credential bytes.
TEST(bundle_settings, round_trips_public_policy_and_rejects_secret_fields)
{
    const auto settings = parse_bundle_settings(
        "version: 1\nsuite: aes-256-gcm\ndefault_key: 17\ntype_keys: {ui: 27, audio: 43}\n");
    EXPECT_EQ(settings.default_key, 17U);
    EXPECT_EQ(settings.type_keys.at(assets::asset_type::ui), 27U);
    EXPECT_EQ(parse_bundle_settings(write_bundle_settings(settings)), settings);

    EXPECT_THROW((void)parse_bundle_settings("version: 1\nsuite: none\nkey: secret\n"),
                 std::invalid_argument);
    EXPECT_THROW((void)parse_bundle_settings(
                     "version: 1\nsuite: aes-256-gcm\ndefault_key: 1\ntype_keys: {ui: 2, ui: 3}\n"),
                 std::invalid_argument);
    EXPECT_THROW((void)parse_bundle_settings("version: 1\nsuite: none\ndefault_key: 1\n"),
                 std::invalid_argument);
}
} // namespace atlas::application
