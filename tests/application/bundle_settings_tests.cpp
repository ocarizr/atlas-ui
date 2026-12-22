/** @file @brief Public bundle settings policy tests. */
#include "../streaming/temporary_assets.hpp"
#include <atlas/application/bundle_settings.hpp>
#include <atlas/application/project_descriptor.hpp>
#include <gtest/gtest.h>

namespace atlas::application
{
/// @brief Absence selects defaults without creating a sidecar. Exact-limit files are parsed.
TEST(bundle_settings, optional_bootstrap_preserves_project_policy)
{
    streaming::tests::temporary_assets files;
    const auto descriptor = files.path().parent_path() / "atlas.project.yaml";
    std::string yaml{"version: 1\n"};
    yaml.resize(std::size_t{64} * 1024, ' ');
    std::ofstream{descriptor, std::ios::binary} << yaml;
    const auto project = load_project_descriptor(descriptor);
    const auto path = bundle_settings_path(project);
    EXPECT_EQ(load_bundle_settings(project), bundle_settings{});
    EXPECT_FALSE(std::filesystem::exists(path));
    std::string policy{"version: 1\nsuite: aes-256-gcm\ndefault_key: 17\n"};
    policy.resize(4096, ' ');
    std::ofstream{path, std::ios::binary} << policy;
    EXPECT_EQ(load_bundle_settings(project).default_key, 17U);
}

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
