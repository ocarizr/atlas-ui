/** @file @brief Plain bundle compatibility and rejection cases. */
#include "plain_v1.hpp"
#include <algorithm>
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
    namespace_id space = parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23");
    asset_ref locale{{space, 1}, asset_type::localization};
    asset_ref script{{space, 2}, asset_type::script};
    asset_ref empty{{space, 3}, asset_type::texture};
    catalog_document draft{space,
                           4,
                           {{locale, {"content", "en.txt"}, 7, 19},
                            {script, {"content", "a.lua"}, 3, 8, "raw", 1, 1, {locale}},
                            {empty, {"content", "a.png"}}}};
    std::vector<payload> inputs{{locale, 7, bytes("Play\nSettings\nQuit\n"), "locale"},
                                {script, 3, bytes("return 7"), "menu"},
                                {empty, 1, {}, "menu"}};
    std::vector<asset_ref> roots{script, empty};
    options profile{8, 96};

    package build()
    {
        return write(catalog::compile(draft), roots, inputs, profile);
    }
};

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

TEST_F(plain_bundle, exact_fit_includes_alignment_and_encoding)
{
    profile.member_bytes = 100;
    auto result = build();
    ASSERT_EQ(result.members.size(), 2U);
    EXPECT_EQ(result.members.front().bytes.size(), 100U);
}

TEST_F(plain_bundle, empty_closure_payload_has_one_header)
{
    roots = {empty};
    inputs.erase(inputs.begin(), inputs.begin() + 2);
    auto result = build();
    ASSERT_EQ(result.members.size(), 1U);
    EXPECT_EQ(result.members.front().bytes.size(), 64U);
}

TEST_F(plain_bundle, rejects_invalid_snapshots_and_payloads_before_replacement)
{
    auto previous = build();
    const auto saved = previous;
    inputs.push_back(inputs.front());
    EXPECT_THROW(previous = build(), std::invalid_argument);
    inputs.pop_back();
    inputs.front().revision++;
    EXPECT_THROW(previous = build(), std::invalid_argument);
    inputs.front().revision--;
    inputs.front().source.type = asset_type::audio;
    EXPECT_THROW(previous = build(), std::invalid_argument);
    inputs.erase(inputs.begin());
    EXPECT_THROW(previous = build(), std::invalid_argument);
    EXPECT_EQ(previous, saved);
}

TEST_F(plain_bundle, refuses_unrepresentable_or_impossible_limits)
{
    profile.member_bytes = 75;
    EXPECT_THROW((void)build(), std::invalid_argument);
    profile = {UINT64_MAX, UINT64_MAX};
    EXPECT_THROW((void)build(), std::invalid_argument);
}

TEST_F(plain_bundle, retains_product_that_depends_on_its_owner)
{
    roots = {locale};
    draft.records.front().products = {{"script", script}, {"icon", empty}};
    auto result = build();
    std::ranges::reverse(draft.records.front().products);
    EXPECT_EQ(result, build());
    inputs.pop_back();
    EXPECT_THROW((void)build(), std::invalid_argument);
}

TEST_F(plain_bundle, prepared_view_checks_identity_revision_and_envelope)
{
    asset_ref view{{space, 4}, asset_type::ui};
    draft.next_local = 5;
    draft.records.push_back({view, {"content", "view.xml"}, 2, 100});
    roots = {view};
    auto document = ui_content::parse_xml({R"(<ui version="1"><element id="root"/></ui>)"});
    ui_content::prepared_view source{view, document, {{view, 2}}, {}, {}};
    auto encoded = ui_content::encode_prepared(source);
    inputs = {{view, 2, encoded, "", representation::prepared}};
    profile = {};
    auto result = build();
    validate(result, catalog::compile(draft), roots, inputs, profile);
    encoded.back() ^= std::byte{1};
    EXPECT_THROW((void)build(), std::invalid_argument);
    source.dependencies.front().revision = 1;
    encoded = ui_content::encode_prepared(source);
    inputs.front().bytes = encoded;
    EXPECT_THROW((void)build(), std::invalid_argument);
}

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
    EXPECT_THROW((void)build(), std::invalid_argument);
}

TEST_F(plain_bundle, rejects_missing_root_with_build_diagnostic)
{
    roots = {{{space, 99}, asset_type::ui}};
    EXPECT_THROW((void)build(), std::invalid_argument);
}

TEST_F(plain_bundle, invalidates_previous_output_on_provenance_or_content_change)
{
    const auto previous = build();
    draft.records.front().settings_version++;
    EXPECT_NE(build(), previous);
    EXPECT_THROW(validate(previous, catalog::compile(draft), roots, inputs, profile),
                 std::invalid_argument);
    draft.records.front().settings_version--;
    inputs[1].bytes = bytes("return 8");
    EXPECT_NE(build(), previous);
    inputs[1].bytes = bytes("return 7");
    draft.records.front().revision++;
    inputs.front().revision++;
    EXPECT_NE(build(), previous);
}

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

TEST_F(plain_bundle, refuses_duplicate_and_foreign_inputs_even_at_matching_count)
{
    inputs.back() = inputs.front();
    EXPECT_THROW((void)build(), std::invalid_argument);
    inputs.back().source.id.space.bytes.front() ^= 1;
    EXPECT_THROW((void)build(), std::invalid_argument);
}

struct mutation
{
    const char* name;
    void (*apply)(package&);
};

class damaged_bundle : public plain_bundle, public testing::WithParamInterface<mutation>
{
};

TEST_P(damaged_bundle, fails_full_validation)
{
    auto result = build();
    GetParam().apply(result);
    EXPECT_THROW(validate(result, catalog::compile(draft), roots, inputs, profile),
                 std::invalid_argument);
}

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
