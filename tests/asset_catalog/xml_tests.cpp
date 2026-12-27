/** @file @brief Strict catalog XML version, canonical round trips and source diagnostics. */
#include <atlas/assets/catalog.hpp>
#include <gtest/gtest.h>

namespace atlas::assets::tests
{
/// @brief A bad record must identify both the supplied document and the failing element.
TEST(asset_catalog_xml, rejects_invalid_record_without_partial_publication)
{
    const auto parsed =
        try_read_xml({"<asset-catalog version='1' namespace='018d0b95cf2673c6a0d7dd8ce5d29b23' "
                      "next-local='2'><asset id='broken'/></asset-catalog>",
                      "menu.xml"});
    ASSERT_NE(parsed.error_if(), nullptr);
    EXPECT_EQ(parsed.error_if()->code, catalog_errc::invalid_xml);
    EXPECT_NE(parsed.error_if()->message.find("menu.xml: asset at byte"), std::string::npos);
}

/// @brief Old catalogs omit the digest; new catalogs round-trip exact SHA-256 bytes.
TEST(asset_catalog_xml, RetainsOptionalSourceDigest)
{
    catalog_document draft{namespace_id{{1}}, 3};
    draft.records.push_back(
        {{asset_id{draft.space, 1}, asset_type::texture}, {"texture", "image.png"}});
    for (const auto& digest : {std::string{}, std::string(64, 'a')})
    {
        draft.records.front().source_hash = digest;
        const auto snapshot = try_compile(draft);
        ASSERT_TRUE(snapshot.has_value());
        const auto xml = try_write_xml(*snapshot.value_if());
        ASSERT_TRUE(xml.has_value());
        const auto loaded = try_read_xml({*xml.value_if()});
        ASSERT_TRUE(loaded.has_value());
        EXPECT_EQ(loaded.value_if()->document(), draft);
    }

    draft.records.front().source_hash = "invalid";
    EXPECT_FALSE(try_compile(draft).has_value());
}

/// @brief Canonical XML retains typed metadata, byte extents and import versions.
TEST(asset_catalog_xml, CanonicalizesAssetOrderAndRetainsMetadata)
{
    catalog_document draft{namespace_id{{1}}, 3};
    const asset_ref menu{asset_id{draft.space, 1}, asset_type::ui};
    const asset_ref script{{draft.space, 2}, asset_type::script};
    draft.records = {{script, {"scripts", "menu.lua"}, 3, 14, "lua", 2, 4},
                     {menu, {"ui", "menu.xml"}, 1, 0, "xml", 5, 6, {script}}};
    const auto first = try_compile(draft);
    ASSERT_TRUE(first.has_value());
    const auto xml = try_write_xml(*first.value_if());
    ASSERT_TRUE(xml.has_value());
    const auto second = try_read_xml({*xml.value_if(), "catalog.xml"});
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second.value_if()->document(), first.value_if()->document());
    EXPECT_EQ(second.value_if()->document().records.front().reference, menu);
    const auto canonical = try_write_xml(*second.value_if());
    ASSERT_TRUE(canonical.has_value());
    EXPECT_EQ(*canonical.value_if(), *xml.value_if());
}

/// @brief Numeric XML escapes cannot truncate a validated logical locator at an embedded NUL.
TEST(asset_catalog_xml, RejectsEscapedLocatorAliases)
{
    catalog_document draft{namespace_id{{1}}, 3};
    draft.records.push_back(
        {{asset_id{draft.space, 1}, asset_type::script}, {"scripts", "menu.lua"}});
    const auto snapshot = try_compile(draft);
    ASSERT_TRUE(snapshot.has_value());
    auto encoded = try_write_xml(*snapshot.value_if());
    ASSERT_TRUE(encoded.has_value());
    auto& xml = *encoded.value_if();
    const auto path = xml.find("menu.lua");
    ASSERT_NE(path, std::string::npos);
    xml.insert(path + 8, "&#0;hidden");
    EXPECT_FALSE(try_read_xml({xml, "catalog.xml"}).has_value());
}

/// @brief Malformed metadata reports the caller-provided name instead of a generic load failure.
class malformed_catalog : public testing::TestWithParam<const char*>
{
};

/// @brief Schema errors cannot produce a partial catalog snapshot.
TEST_P(malformed_catalog, RejectsUnknownOrMalformedDocument)
{
    const auto parsed = try_read_xml({GetParam(), "project/assets.xml"});
    ASSERT_NE(parsed.error_if(), nullptr);
    EXPECT_NE(parsed.error_if()->message.find("project/assets.xml"), std::string::npos);
}

INSTANTIATE_TEST_SUITE_P(
    documents, malformed_catalog,
    testing::Values(
        "<asset-catalog", "<manifest/>",
        "<asset-catalog version='2' namespace='018d0b95cf2673c6a0d7dd8ce5d29b23' next-local='1'/>",
        "<asset-catalog version='1' version='1' namespace='018d0b95cf2673c6a0d7dd8ce5d29b23' "
        "next-local='1'/>",
        "<asset-catalog version='1' namespace='018d0b95cf2673c6a0d7dd8ce5d29b23' "
        "next-local='1'><unknown/></asset-catalog>",
        "<!DOCTYPE asset-catalog><asset-catalog version='1' "
        "namespace='018d0b95cf2673c6a0d7dd8ce5d29b23' next-local='1'/>"));
} // namespace atlas::assets::tests
