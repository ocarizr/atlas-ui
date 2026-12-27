/** @file @brief Public bundle settings policy tests. */
#include "../streaming/temporary_assets.hpp"
#include <atlas/application/bundle_settings.hpp>
#include <atlas/application/package_launch.hpp>
#include <atlas/application/project_descriptor.hpp>
#include <atlas/application/settings_yaml.hpp>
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
    if (!project)
    {
        FAIL() << "Missing project";
        return;
    }

    const auto path = bundle_settings_path(*project);
    if (!path)
    {
        FAIL() << "Missing path";
        return;
    }

    EXPECT_EQ(load_bundle_settings(*project), bundle_settings{});
    EXPECT_FALSE(std::filesystem::exists(*path));
    std::string policy{"version: 1\nsuite: aes-256-gcm\ndefault_key: 17\n"};
    policy.resize(4096, ' ');
    std::ofstream{*path, std::ios::binary} << policy;
    const auto settings = load_bundle_settings(*project);
    if (!settings)
    {
        FAIL() << "Missing settings";
        return;
    }

    EXPECT_EQ(settings->default_key, 17U);
}

/// @brief Check strict public policy syntax and a round trip without credential bytes.
TEST(bundle_settings, round_trips_public_policy_and_rejects_secret_fields)
{
    const auto settings = parse_bundle_settings(
        "version: 1\nsuite: aes-256-gcm\ndefault_key: 17\ntype_keys: {ui: 27, audio: 43}\n");
    if (!settings)
    {
        FAIL() << "Missing settings";
        return;
    }

    EXPECT_EQ(settings->default_key, 17U);
    const auto ui = settings->type_keys.find(assets::asset_type::ui);
    ASSERT_NE(ui, settings->type_keys.end());
    EXPECT_EQ(ui->second, 27U);
    const auto written = write_bundle_settings(*settings);
    if (!written)
    {
        FAIL() << "Missing written";
        return;
    }

    EXPECT_EQ(parse_bundle_settings(*written), settings);

    EXPECT_FALSE(parse_bundle_settings("version: 1\nsuite: none\nkey: secret\n"));
    EXPECT_FALSE(parse_bundle_settings(
        "version: 1\nsuite: aes-256-gcm\ndefault_key: 1\ntype_keys: {ui: 2, ui: 3}\n"));
    EXPECT_FALSE(parse_bundle_settings("version: 1\nsuite: none\ndefault_key: 1\n"));
}

/// @brief Malformed settings and credentials fail without returning partially populated values.
TEST(bundle_settings, invalid_credential_inputs_fail_without_publication)
{
    EXPECT_FALSE(parse_key_id("0"));
    EXPECT_FALSE(parse_key_id("4294967296"));
    EXPECT_FALSE(parse_bundle_settings("version: 1\nsuite: none\n---\nversion: 1\nsuite: none"));
    asset_crypto::secret key{};
    const auto original = key.bytes;
    EXPECT_FALSE(decode_bundle_key("bad", key));
    EXPECT_FALSE(decode_bundle_key(std::string(63, 'a') + "g", key));
    EXPECT_EQ(original, key.bytes);
}

/// @brief Retain quoted scalars and sequence structure, rejecting ambiguous input.
TEST(settings_yaml, handles_escaped_scalars_and_rejects_duplicate_or_recursive_maps)
{
    const std::string text = "a\\\"b\r\n#c";
    const auto source = read_yaml("name: " + quote_yaml(text) + "\nentries: [one, two]");
    if (!source)
    {
        FAIL() << "Missing source";
        return;
    }

    EXPECT_EQ(source->text("name"), text);
    const auto* entries = source->find("entries");
    ASSERT_NE(entries, nullptr);
    ASSERT_TRUE(entries->is_sequence());
    EXPECT_EQ(entries->items.size(), 2U);
    EXPECT_FALSE(read_yaml("a: true\na: false"));
    EXPECT_FALSE(read_yaml("loop: &a [*a]"));
}

/// @brief Round trip launch metadata without accepting another project's palette.
TEST(package_launch, round_trips_escaped_names_and_rejects_foreign_palette)
{
    streaming::tests::temporary_assets files;
    const auto path = files.path().parent_path() / "atlas.launch.yaml";
    package_launch launch{"Quoted: \"Game\"", "1.0",
                          assets::parse_id("018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000001"),
                          true};
    const auto bytes = write_package_launch(launch);
    if (!bytes)
    {
        FAIL() << "Missing bytes";
        return;
    }

    std::ofstream{path, std::ios::binary} << *bytes;
    const auto decoded = read_package_launch(path);
    if (!decoded)
    {
        FAIL() << "Missing decoded";
        return;
    }

    EXPECT_EQ(decoded->name, launch.name);
    EXPECT_TRUE(decoded->encrypted);
    EXPECT_EQ(decoded->flow, launch.flow);
    std::ofstream{path, std::ios::binary}
        << *bytes << "\npalette: 018d0b95cf2673c6a0d7dd8ce5d29b24:0000000000000002";
    EXPECT_FALSE(read_package_launch(path));
}
} // namespace atlas::application
