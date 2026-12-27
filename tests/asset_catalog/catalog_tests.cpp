/** @file @brief Asset identity allocation, relocation and immutable catalog compilation. */
#include <atlas/assets/catalog.hpp>
#include <bit>
#include <gtest/gtest.h>

namespace atlas::assets::tests
{
/// @brief Formatting and parsing never turn an invalid identity into a usable sentinel.
TEST(persistent_assets, rejects_invalid_identities_before_publication)
{
    EXPECT_FALSE(try_parse_namespace("00000000000000000000000000000000").has_value());
    EXPECT_FALSE(try_parse_namespace("018D0b95cf2673c6a0d7dd8ce5d29b23").has_value());
    EXPECT_FALSE(try_parse_id("018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000000").has_value());
    EXPECT_FALSE(try_parse_id("018d0b95cf2673c6a0d7dd8ce5d29b23:ffffffffffffffff").has_value());
    EXPECT_FALSE(try_format_id({}).has_value());
    EXPECT_FALSE(try_parse_type("UI").has_value());
    constexpr auto unknown_tag = std::bit_cast<asset_type>(std::uint8_t{255});
    EXPECT_FALSE(try_format_type(unknown_tag).has_value());
}

/// @brief Fixture helpers preserve the reserved identity on failure, never a usable catalog.
TEST(persistent_assets, refused_candidates_cannot_be_published)
{
    catalog_document invalid{};
    EXPECT_EQ(allocate_id(invalid), asset_id{});
    EXPECT_EQ(parse_id("invalid"), asset_id{});
    EXPECT_TRUE(format_id({}).empty());
    const auto rejected = catalog::compile(invalid);
    EXPECT_FALSE(rejected.valid());
    EXPECT_FALSE(rejected.try_resolve({}).has_value());
    EXPECT_TRUE(write_xml(rejected).empty());
    EXPECT_FALSE(read_xml({"<broken/>"}).valid());
}

/// @brief Exhaustion is different from invalid metadata and cannot advance the watermark.
TEST(persistent_assets, preserves_exhausted_watermark)
{
    catalog_document draft{namespace_id{{1}}, UINT64_MAX};
    const auto result = try_allocate_id(draft);
    ASSERT_NE(result.error_if(), nullptr);
    EXPECT_EQ(result.error_if()->code, catalog_errc::exhausted);
    EXPECT_EQ(draft.next_local, UINT64_MAX);
}

/// @brief Reopening a moved catalog retains references and does not reuse removed ordinals.
TEST(persistent_assets, PreservesIdentityThroughMoveAndRestart)
{
    catalog_document draft{namespace_id{{1}}, 3};
    const asset_ref original{asset_id{draft.space, 1}, asset_type::texture};
    const asset_id removed{draft.space, 2};
    draft.records.push_back({original, {"textures", "old/icon.png"}, 4, 19});
    const auto initial = try_compile(draft);
    ASSERT_TRUE(initial.has_value());
    draft.records.front().source.path = "new/icon.png";
    const auto renamed = try_compile(draft);
    ASSERT_TRUE(renamed.has_value());
    const auto xml = try_write_xml(*renamed.value_if());
    ASSERT_TRUE(xml.has_value());
    const auto moved = try_read_xml({*xml.value_if(), "reopened.xml"});
    ASSERT_TRUE(moved.has_value());
    EXPECT_EQ(initial.value_if()->document().records.front().source.path, "old/icon.png");
    const auto resolved = moved.value_if()->try_resolve(original);
    ASSERT_TRUE(resolved.has_value());
    EXPECT_EQ(resolved.value_if()->revision, 4U);
    EXPECT_EQ(resolved.value_if()->byte_size, 19U);
    const auto encoded = try_format_id(original.id);
    ASSERT_TRUE(encoded.has_value());
    const auto parsed = try_parse_id(*encoded.value_if());
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(*parsed.value_if(), original.id);
    auto reopened = moved.value_if()->document();
    const auto allocated = try_allocate_id(reopened);
    ASSERT_TRUE(allocated.has_value());
    EXPECT_GT(allocated.value_if()->local, removed.local);
    const auto wrong = moved.value_if()->try_resolve({original.id, asset_type::script});
    ASSERT_NE(wrong.error_if(), nullptr);
    EXPECT_EQ(wrong.error_if()->code, catalog_errc::type_mismatch);
    const auto missing = moved.value_if()->try_resolve({removed, asset_type::texture});
    ASSERT_NE(missing.error_if(), nullptr);
    EXPECT_EQ(missing.error_if()->code, catalog_errc::missing);
}

/// @brief Reject the whole draft and identify the offending invariant.
void expect_rejection(const catalog_document& draft, catalog_errc code)
{
    const auto result = try_compile(draft);
    ASSERT_NE(result.error_if(), nullptr);
    EXPECT_EQ(result.error_if()->code, code);
    EXPECT_EQ(result.value_if(), nullptr);
}

/// @brief Copied metadata and foreign IDs cannot create ambiguous local references.
TEST(persistent_assets, RejectsDuplicatesAndForeignOwnership)
{
    catalog_document draft{namespace_id{{1}}, 3};
    draft.records.push_back({{asset_id{draft.space, 1}, asset_type::ui}, {"ui", "menu.xml"}});
    auto copy = draft.records.front();
    copy.source.path = "copy.xml";
    draft.records.push_back(copy);
    expect_rejection(draft, catalog_errc::invalid_identity);
    draft.records.back().reference.id = {draft.space, 2};
    draft.records.back().source.path = "MENU.XML";
    expect_rejection(draft, catalog_errc::invalid_path);
    draft.records.pop_back();
    draft.records.front().reference.id.space = namespace_id{{2}};
    expect_rejection(draft, catalog_errc::invalid_identity);
}

/// @brief Explicit dependency edges are typed and acyclic; derived links can point back to a
/// source.
TEST(persistent_assets, ValidatesDependencyClosureAndProductRoles)
{
    catalog_document draft{namespace_id{{1}}, 3};
    const asset_ref source{asset_id{draft.space, 1}, asset_type::ui};
    const asset_ref preview{{draft.space, 2}, asset_type::texture};
    draft.records = {{source, {"ui", "menu.xml"}}, {preview, {"textures", "preview.png"}}};
    draft.records[0].products = {{"preview", preview}};
    draft.records[1].dependencies = {source};
    EXPECT_TRUE(try_compile(draft).has_value());
    draft.records[0].dependencies = {preview};
    expect_rejection(draft, catalog_errc::cycle);
    draft.records[0].dependencies.clear();
    draft.records[0].products.front().target.type = asset_type::shader;
    expect_rejection(draft, catalog_errc::type_mismatch);
    draft.records[0].products.front().target = preview;
    draft.records[0].products.push_back(draft.records[0].products.front());
    expect_rejection(draft, catalog_errc::invalid_metadata);
    draft.records[0].products.pop_back();
    draft.records.pop_back();
    expect_rejection(draft, catalog_errc::missing);
}

/// @brief A malformed draft cannot lower the watermark and issue an already used identity.
TEST(persistent_assets, RejectsAllocationBelowExistingRecord)
{
    catalog_document draft{namespace_id{{1}}, 3};
    draft.records.push_back({{asset_id{draft.space, 1}, asset_type::ui}, {"ui", "menu.xml"}});
    draft.next_local = 1;
    EXPECT_FALSE(try_allocate_id(draft).has_value());
    EXPECT_EQ(draft.next_local, 1U);
    expect_rejection(draft, catalog_errc::invalid_identity);
}

/// @brief Reject oversized metadata before sorting individual records.
TEST(persistent_assets, RejectsUnboundedMetadata)
{
    catalog_document draft{namespace_id{{1}}, 3};
    draft.records.resize(4097);
    EXPECT_FALSE(try_compile(std::move(draft)).has_value());
}

/// @brief Invalid portable locators are rejected before any filesystem operation.
class invalid_asset_path : public testing::TestWithParam<const char*>
{
};

/// @brief Both directory traversal and Windows path aliases fail lexical validation.
TEST_P(invalid_asset_path, RejectsUnsafeLocator)
{
    catalog_document draft{namespace_id{{1}}, 3};
    draft.records.push_back(
        {{asset_id{draft.space, 1}, asset_type::script}, {"scripts", GetParam()}});
    expect_rejection(draft, catalog_errc::invalid_path);
}

INSTANTIATE_TEST_SUITE_P(paths, invalid_asset_path,
                         testing::Values("../script.lua", "C:/script.lua", "a\\b.lua", "a//b.lua",
                                         "a/./b.lua", "a/NUL.lua", "a/file.lua.", "file.lua:stream",
                                         "/script.lua", ""));
} // namespace atlas::assets::tests
