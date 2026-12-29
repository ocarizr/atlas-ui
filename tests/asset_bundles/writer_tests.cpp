/** @file @brief Plain bundle compatibility and rejection cases. */
#include "../streaming/temporary_assets.hpp"
#include "plain_v1.hpp"
#include <algorithm>
#include <array>
#include <atlas/asset_bundles/writer.hpp>
#include <atlas/ui_content/prepared.hpp>
#include <gtest/gtest.h>
#include <stdexcept>

namespace atlas::asset_bundles
{
namespace
{
using namespace assets;

/// @brief Borrow literal bytes for a complete build.
std::span<const std::byte> bytes(std::string_view value)
{
    return std::as_bytes(std::span(value));
}

/// @brief Compare every wire byte against independent little-endian fixtures.
std::string hex(const buffer& data)
{
    std::string result;
    for (auto b : data)
    {
        constexpr std::string_view digits = "0123456789abcdef";
        auto n = std::to_integer<unsigned>(b);
        result += digits[n >> 4];
        result += digits[n & 15];
    }

    return result;
}

/// @brief Logical compatibility vector with the production header size.
struct plain_bundle : testing::Test
{
    /// @brief Namespace from the compatibility example.
    namespace_id space = parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23");
    /// @brief Required localization dependency.
    asset_ref locale{{space, 1}, asset_type::localization};
    /// @brief Script that requires localization.
    asset_ref script{{space, 2}, asset_type::script};
    /// @brief Texture with an empty payload.
    asset_ref empty{{space, 3}, asset_type::texture};
    /// @brief Catalog provenance for the fixture inputs.
    catalog_document draft{space,
                           4,
                           {{locale, {"content", "en.txt"}, 7, 19},
                            {script, {"content", "a.lua"}, 3, 8, "raw", 1, 1, {locale}},
                            {empty, {"content", "a.png"}}}};
    /// @brief Borrowed logical inputs and their context assignments.
    std::vector<payload> inputs{{locale, 7, bytes("Play\nSettings\nQuit\n"), "locale"},
                                {script, 3, bytes("return 7"), "menu"},
                                {empty, 1, {}, "menu"}};
    /// @brief Selected roots for dependency traversal.
    std::vector<asset_ref> roots{script, empty};
    /// @brief Small chunks and a ceiling that forces locale rollover.
    options profile{8, 96};

    /// @brief Compile the current catalog and build a package.
    auto attempt()
    {
        return write(catalog::compile(draft), roots, inputs, profile);
    }

    /// @brief Positive fixtures always require fully verified output.
    package build()
    {
        auto candidate = attempt();
        EXPECT_TRUE(candidate.has_value());
        return candidate.has_value() ? std::move(*candidate.value_if()) : package{};
    }

    /// @brief Exercise the caller publication boundary with the last good generation.
    bool replace(package& previous)
    {
        auto candidate = attempt();
        if (!candidate.has_value())
        {
            return false;
        }

        previous = std::move(*candidate.value_if());
        return true;
    }
};

/// @brief Compare every wire byte across input permutations and source relocation.
TEST_F(plain_bundle, matches_frozen_v1_after_relocation_and_permutation)
{
    auto original = build();
    ASSERT_EQ(original.members.size(), 3U);
    EXPECT_EQ(hex(original.manifest), plain_v1[0]);
    for (std::size_t i = 0; i < 3; ++i)
    {
        EXPECT_EQ(hex(original.members[i].bytes), plain_v1[i + 1]);
    }

    std::ranges::reverse(inputs);
    std::ranges::reverse(roots);
    draft.records.front().source.path = "other.txt";
    std::ranges::reverse(draft.records);
    EXPECT_EQ(build(), original);
}

/// @brief Accept an encoded extent ending exactly at the ceiling.
TEST_F(plain_bundle, exact_fit_includes_alignment_and_encoding)
{
    profile.member_bytes = 100;
    auto result = build();
    ASSERT_EQ(result.members.size(), 2U);
    EXPECT_EQ(result.members.front().bytes.size(), 100U);
}

/// @brief Select compression by stored size while preserving a plain profile when no chunk wins.
TEST_F(plain_bundle, compresses_repetitive_chunks_and_preserves_plain_media)
{
    buffer data(4099, std::byte{'X'});
    draft.records.front().byte_size = data.size();
    roots = {locale};
    inputs = {{locale, 7, data}};
    profile = {.chunk_bytes = 1024};
    const auto plain = build();
    profile.codec = compression::zstd;
    const auto compressed = build();
    ASSERT_EQ(compressed.members.size(), 1U);
    EXPECT_LT(compressed.members.front().bytes.size(), plain.members.front().bytes.size() / 4);
    EXPECT_EQ(compressed.manifest[6], std::byte{1});
    EXPECT_EQ(compressed.members.front().bytes[6], std::byte{1});
    EXPECT_EQ(compressed, build());
    ASSERT_TRUE(validate(compressed, catalog::compile(draft), roots, inputs, profile).has_value());

    const auto media = asset_ref{locale.id, asset_type::video};
    draft.records = {{media, {"content", "menu.webm"}, 7, data.size()}};
    roots = {media};
    inputs.front().source = media;
    const auto packaged_media = build();
    profile.codec = compression::none;
    EXPECT_EQ(packaged_media, build());
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) -- Exercise codec rejection.
    profile.codec = static_cast<compression>(255);
    EXPECT_FALSE(attempt().has_value());
}

/// @brief Keep a header-only member when the selection has no payload bytes.
TEST_F(plain_bundle, empty_closure_payload_has_one_header)
{
    roots = {empty};
    inputs.erase(inputs.begin(), inputs.begin() + 2);
    auto result = build();
    ASSERT_EQ(result.members.size(), 1U);
    EXPECT_EQ(result.members.front().bytes.size(), 64U);
}

/// @brief Preserve the previous package when validation fails.
TEST_F(plain_bundle, rejects_invalid_snapshots_and_payloads_before_replacement)
{
    auto previous = build();
    const auto saved = previous;
    inputs.push_back(inputs.front());
    EXPECT_FALSE(replace(previous));
    inputs.pop_back();
    inputs.front().revision++;
    EXPECT_FALSE(replace(previous));
    inputs.front().revision--;
    inputs.front().source.type = asset_type::audio;
    EXPECT_FALSE(replace(previous));
    inputs.erase(inputs.begin());
    EXPECT_FALSE(replace(previous));
    EXPECT_EQ(previous, saved);
}

/// @brief Reject out-of-range chunk sizes and insufficient member space.
TEST_F(plain_bundle, refuses_unrepresentable_or_impossible_limits)
{
    profile.member_bytes = 75;
    EXPECT_FALSE(attempt().has_value());
    profile = {UINT64_MAX, UINT64_MAX};
    EXPECT_FALSE(attempt().has_value());
}

/// @brief Retain products that have a required edge back to the owner.
TEST_F(plain_bundle, retains_product_that_depends_on_its_owner)
{
    roots = {locale};
    draft.records.front().products = {{"script", script}, {"icon", empty}};
    auto result = build();
    std::ranges::reverse(draft.records.front().products);
    EXPECT_EQ(result, build());
    inputs.pop_back();
    EXPECT_FALSE(attempt().has_value());
}

/// @brief Verify valid prepared input and reject corruption and stale revisions.
TEST_F(plain_bundle, prepared_view_checks_identity_revision_and_envelope)
{
    asset_ref view{{space, 4}, asset_type::ui};
    draft.next_local = 5;
    draft.records.push_back({view, {"content", "view.xml"}, 2, 100});
    roots = {view};
    auto document = ui_content::parse_xml({R"(<ui version="1"><element id="root"/></ui>)"});
    ASSERT_TRUE(document);
    ui_content::prepared_view source{view, *document, {{view, 2}}, {}, {}};
    auto encoded = ui_content::try_encode_prepared(source);
    if (!encoded)
    {
        FAIL() << "Missing encoded";
        return;
    }

    inputs = {{view, 2, *encoded, "", representation::prepared}};
    profile = {};
    auto result = build();
    ASSERT_TRUE(validate(result, catalog::compile(draft), roots, inputs, profile).has_value());
    encoded->back() ^= std::byte{1};
    EXPECT_FALSE(attempt().has_value());
    source.dependencies.front().revision = 1;
    encoded = ui_content::try_encode_prepared(source);
    if (!encoded)
    {
        FAIL() << "Missing encoded";
        return;
    }

    inputs.front().bytes = *encoded;
    EXPECT_FALSE(attempt().has_value());
}

/// @brief Exercise each prepared text extension against a mounted bundle.
struct text_box_bundle : plain_bundle, testing::WithParamInterface<unsigned>
{
};

/// @brief Mount plain, rich and preset fields with their catalog resources.
TEST_P(text_box_bundle, loads_project_typography)
{
    const asset_ref view{{space, 4}, asset_type::ui};
    const asset_ref font{{space, 5}, asset_type::font};
    draft.next_local = 6;
    const auto view_index = draft.records.size();
    draft.records.push_back({view, {"content", "field.xml"}, 1, 100, "raw", 1, 1, {font}});
    draft.records.push_back({font, {"content", "demo.ttf"}, 1, 4});
    roots = {view};
    ui_content::prepared_view source{view, {}, {{view, 1}, {font, 1}}, {}, {}};
    auto& field = source.view.elements.emplace_back();
    field.id = "field";
    field.panel = ui::leaf_layout{};
    auto& box_data = field.text_box.emplace();
    box_data.font = font;
    const asset_ref style{{space, 6}, asset_type::text_style};
    constexpr std::string_view xml = R"(<text-style version="1" name="Title" size="30"/>)";
    if (GetParam() >= 20)
    {
        box_data.options.rich.emplace();
    }

    if (GetParam() == 21)
    {
        draft.next_local = 7;
        draft.records[view_index].dependencies.push_back(style);
        draft.records.push_back({style, {"content", "title.xml"}, 1, xml.size()});
        source.dependencies.push_back({style, 1});
        box_data.preset.emplace().source = style;
    }

    const auto encoded = ui_content::try_encode_prepared(source);
    if (!encoded)
    {
        FAIL() << "expected prepared field";
        return;
    }

    inputs = {{view, 1, *encoded, "", representation::prepared}, {font, 1, bytes("font")}};
    if (GetParam() == 21)
    {
        inputs.push_back({style, 1, bytes(xml)});
    }

    ASSERT_GT(encoded->size(), 4U);
    EXPECT_EQ(std::to_integer<unsigned>((*encoded)[4]), GetParam());
    profile = {};
    const auto package = build();
    streaming::tests::temporary_assets files;
    const auto root = files.path().parent_path();
    const auto publish = [&](std::string_view name, std::span<const std::byte> data)
    {
        std::ofstream file{root / name, std::ios::binary};
        file.write(reinterpret_cast<const char*>(data.data()),
                   static_cast<std::streamsize>(data.size()));
        ASSERT_TRUE(file);
    };
    publish("manifest.atlas", package.manifest);
    for (const auto& member : package.members)
    {
        publish(member.name, member.bytes);
    }

    jobs::job_system workers{2};
    streaming::catalog_streamer mount{
        workers, streaming::bundle_mount{.directory = root, .manifest = "manifest.atlas"}};
    ASSERT_TRUE(mount.valid());
    auto loaded = ui_content::load_prepared(view, {mount});
    if (!loaded)
    {
        FAIL() << "expected mounted field";
        return;
    }

    auto instance = ui_content::build_prepared(*loaded, {mount});
    ASSERT_TRUE(instance);
    const auto* box = instance->input().find_text_box(instance->find("field"));
    ASSERT_NE(box, nullptr);
    EXPECT_EQ(box->font(), "font");
    EXPECT_EQ(box->options().style.size, GetParam() == 21 ? 30 : 16);
}

INSTANTIATE_TEST_SUITE_P(prepared_ui, text_box_bundle,
                         testing::ValuesIn(std::array{19U, 20U, 21U}));

/// @brief Exercise the exact member-count boundary.
TEST_F(plain_bundle, accepts_member_limit_then_rejects_one_more)
{
    roots = {locale};
    profile = {1, 68};
    buffer data(4097, std::byte{255});
    draft.records.front().byte_size = 4096;
    inputs = {{locale, 7, std::span(data).first(4096)}};
    EXPECT_EQ(build().members.size(), 4096U);
    draft.records.front().byte_size++;
    inputs.front().bytes = data;
    EXPECT_FALSE(attempt().has_value());
}

/// @brief Reject a root absent from the snapshot.
TEST_F(plain_bundle, rejects_missing_root_with_build_diagnostic)
{
    roots = {{{space, 99}, asset_type::ui}};
    const auto rejected = attempt();
    ASSERT_NE(rejected.error_if(), nullptr);
    EXPECT_EQ(rejected.error_if()->code, bundle_errc::selection);
    EXPECT_EQ(rejected.error_if()->message, "Missing or mistyped bundle root");
}

/// @brief Check invalidation on provenance, byte or revision changes.
TEST_F(plain_bundle, invalidates_previous_output_on_provenance_or_content_change)
{
    const auto previous = build();
    draft.records.front().settings_version++;
    EXPECT_NE(build(), previous);
    EXPECT_FALSE(validate(previous, catalog::compile(draft), roots, inputs, profile).has_value());
    draft.records.front().settings_version--;
    inputs[1].bytes = bytes("return 8");
    EXPECT_NE(build(), previous);
    inputs[1].bytes = bytes("return 7");
    draft.records.front().revision++;
    inputs.front().revision++;
    EXPECT_NE(build(), previous);
}

/// @brief Deduplicate a shared dependency and verify a padded binary tail.
TEST_F(plain_bundle, encodes_binary_tail_and_shared_dependencies_once)
{
    roots.push_back(locale);
    const std::array binary{std::byte{255}};
    draft.records.back().byte_size = 1;
    inputs.back().bytes = binary;
    const auto result = build();
    ASSERT_EQ(result.members.size(), 3U);
    const auto& last = result.members.back().bytes;
    ASSERT_EQ(last.size(), 84U);
    EXPECT_TRUE(std::ranges::equal(std::span(last).last(4), bytes("/w==")));
}

/// @brief Check identity uniqueness and namespace despite a matching input count.
TEST_F(plain_bundle, refuses_duplicate_and_foreign_inputs_even_at_matching_count)
{
    inputs.back() = inputs.front();
    EXPECT_FALSE(attempt().has_value());
    inputs.back().source.id.space.bytes.front() ^= 1;
    EXPECT_FALSE(attempt().has_value());
}

/// @brief Named change to an otherwise valid candidate.
struct mutation
{
    /// @brief Stable parameterized test suffix.
    const char* name;
    /// @brief Change applied to a candidate before validation.
    void (*apply)(package&);
};

/// @brief Exercise each change against a fresh package.
class damaged_bundle : public plain_bundle, public testing::WithParamInterface<mutation>
{
};

/// @brief Reject each damaged candidate during full validation.
TEST_P(damaged_bundle, fails_full_validation)
{
    auto result = build();
    GetParam().apply(result);
    EXPECT_FALSE(validate(result, catalog::compile(draft), roots, inputs, profile).has_value());
}

/// @brief Independent mutations of framing, extents, payload, padding and names.
constexpr mutation damage[] = {{"count",
                                [](package& p)
                                {
                                    p.manifest[64] ^= std::byte{1};
                                }},
                               {"short_manifest",
                                [](package& p)
                                {
                                    p.manifest.pop_back();
                                }},
                               {"short_member",
                                [](package& p)
                                {
                                    p.members.back().bytes.pop_back();
                                }},
                               {"padding",
                                [](package& p)
                                {
                                    p.members.front().bytes[76] = std::byte{1};
                                }},
                               {"payload",
                                [](package& p)
                                {
                                    p.members.back().bytes.back() ^= std::byte{1};
                                }},
                               {"header",
                                [](package& p)
                                {
                                    p.members.front().bytes[0] ^= std::byte{1};
                                }},
                               {"escape",
                                [](package& p)
                                {
                                    p.members.front().name = "../alias";
                                }},
                               {"missing_member", [](package& p)
                                {
                                    p.members.pop_back();
                                }}};
INSTANTIATE_TEST_SUITE_P(plain, damaged_bundle, testing::ValuesIn(damage),
                         [](const testing::TestParamInfo<mutation>& info)
                         {
                             return info.param.name;
                         });
} // namespace
} // namespace atlas::asset_bundles
