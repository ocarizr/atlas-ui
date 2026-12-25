/** @file @brief Validate atlas packing without a native font or graphics device. */
#include <array>
#include <atlas/ui_text/glyph_atlas.hpp>
#include <atlas/ui_text/paint.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_text::tests
{
namespace
{
/// @brief Build a small label with one distinct reusable mask and two placements.
text_layout sample(std::uint8_t alpha)
{
    text_layout layout;
    layout.bitmaps.push_back({2, 2, {alpha, alpha, alpha, alpha}});
    layout.glyphs = {{{0, 0, 2, 2}, 0}, {{3, 0, 2, 2}, 0}};
    return layout;
}
} // namespace

/// @brief Equal masks share one region, and transparent white gutters isolate samples.
TEST(glyph_atlas, DeduplicatesMasksAcrossLabels)
{
    const std::array labels{sample(90), sample(90)};
    const auto candidate = glyph_atlas::pack(labels, {4, 1});
    ASSERT_NE(candidate.value_if(), nullptr);
    const auto& atlas = **candidate.value_if();
    ASSERT_EQ(atlas.pages().size(), 1U);
    const auto left = atlas.label(0);
    const auto right = atlas.label(1);
    ASSERT_NE(left.value_if(), nullptr);
    ASSERT_NE(right.value_if(), nullptr);
    ASSERT_EQ(left.value_if()->size(), 2U);
    ASSERT_EQ(right.value_if()->size(), 2U);
    EXPECT_EQ((*left.value_if())[0].uv, (*right.value_if())[1].uv);
    const auto& pixels = atlas.pages()[0].rgba;
    EXPECT_EQ(pixels[0], std::byte{255});
    EXPECT_EQ(pixels[3], std::byte{0});
    EXPECT_EQ(pixels[23], std::byte{90});
}

/// @brief Distinct masks respect the page quota and invalid input never publishes a partial atlas.
TEST(glyph_atlas, RejectsPagePressureAndInvalidMask)
{
    std::array labels{sample(90), sample(91)};
    const auto rejected = glyph_atlas::pack(labels, {4, 1});
    ASSERT_NE(rejected.error_if(), nullptr);
    EXPECT_EQ(rejected.error_if()->code, text_errc::page_limit);
    const auto candidate = glyph_atlas::pack(labels, {4, 2});
    ASSERT_NE(candidate.value_if(), nullptr);
    const auto& atlas = **candidate.value_if();
    EXPECT_EQ(atlas.pages().size(), 2U);
    labels[1].bitmaps[0].coverage.clear();
    const auto malformed = glyph_atlas::pack(labels, {4, 2});
    ASSERT_NE(malformed.error_if(), nullptr);
    EXPECT_EQ(malformed.error_if()->code, text_errc::invalid_mask);
}

/// @brief Addressing an absent label or using a reserved texture must not yield quads.
TEST(glyph_atlas, rejects_invalid_label_and_texture_range)
{
    const auto packed = glyph_atlas::pack({});
    ASSERT_NE(packed.value_if(), nullptr);
    const auto missing = glyph_quads(**packed.value_if(), {});
    ASSERT_NE(missing.error_if(), nullptr);
    EXPECT_EQ(missing.error_if()->code, text_errc::label_index);
    const auto invalid =
        glyph_quads(**packed.value_if(), {.origin = {}, .clip = {}, .first_texture_key = 0});
    ASSERT_NE(invalid.error_if(), nullptr);
    EXPECT_EQ(invalid.error_if()->code, text_errc::request);
}

/// @brief Viewport placement preserves tint and uses the caller's texture namespace.
TEST(glyph_atlas, EmitsOnlyVisibleGlyphQuads)
{
    const std::array labels{sample(120)};
    const auto candidate = glyph_atlas::pack(labels, {4, 1});
    ASSERT_NE(candidate.value_if(), nullptr);
    const auto& atlas = **candidate.value_if();
    const auto painted = glyph_quads(atlas, {.origin = {5, 2},
                                             .clip = {0, 0, 8, 8},
                                             .color = {1, 0, 0, 0.5f},
                                             .first_texture_key = 55});
    ASSERT_NE(painted.value_if(), nullptr);
    auto& quads = *painted.value_if();
    ASSERT_EQ(quads.size(), 1U);
    EXPECT_EQ(quads[0].bounds.x, 5.f);
    EXPECT_EQ(quads[0].texture, 55U);
    EXPECT_EQ(quads[0].vertices[0].color[3], 0.5f);
}

/// @brief The public request guard applies before platform dispatch.
TEST(text_requests, RejectsInvalidDpiAndProvidesAnEmptyLayout)
{
    const auto invalid = shape({.text = "Atlas", .dpi = 0});
    ASSERT_NE(invalid.error_if(), nullptr);
    EXPECT_EQ(invalid.error_if()->code, text_errc::request);
    const auto empty = shape({});
    ASSERT_NE(empty.value_if(), nullptr);
    EXPECT_EQ(empty.value_if()->lines, 0U);
    if (!available())
    {
        const auto unavailable = shape({.text = "Atlas"});
        ASSERT_NE(unavailable.error_if(), nullptr);
        EXPECT_EQ(unavailable.error_if()->code, text_errc::unavailable);
    }
}
} // namespace atlas::ui_text::tests
