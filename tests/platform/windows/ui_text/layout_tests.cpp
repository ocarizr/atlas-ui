/** @file @brief Windows DirectWrite layout reference behavior without image goldens. */
#include <algorithm>
#include <atlas/ui_text/paint.hpp>
#include <atlas/ui_text/text_layout.hpp>
#include <gtest/gtest.h>

/// @brief Trim a long one-line caption within the requested cell width.
TEST(ui_text_layout, ellipsizes_one_line_at_the_requested_width)
{
    atlas::ui_text::text_request request{
        .text = "Long localized caption that exceeds the cell", .width = 90.F, .wrap = false};
    const auto complete = atlas::ui_text::shape(request);
    ASSERT_NE(complete.value_if(), nullptr);
    EXPECT_GT(complete.value_if()->size.width, request.width);
    request.ellipsis = true;
    const auto trimmed_result = atlas::ui_text::shape(request);
    ASSERT_NE(trimmed_result.value_if(), nullptr);
    const auto& trimmed = *trimmed_result.value_if();
    EXPECT_LE(trimmed.size.width, request.width);
    EXPECT_EQ(trimmed.lines, 1U);
    EXPECT_FALSE(trimmed.glyphs.empty());
}

namespace atlas::ui_text::tests
{
/// @brief Logical wrapping is stable across raster densities, while mask coverage grows.
TEST(native_text, WrapsAtLogicalWidthAndRasterizesAtPhysicalDpi)
{
    text_request request{.text = "Inspector properties and layout", .width = 85};
    const auto low_result = shape(request);
    ASSERT_NE(low_result.value_if(), nullptr);
    const auto& low = *low_result.value_if();
    request.dpi = 192;
    const auto high_result = shape(request);
    ASSERT_NE(high_result.value_if(), nullptr);
    const auto& high = *high_result.value_if();
    EXPECT_GT(low.lines, 1U);
    EXPECT_EQ(low.lines, high.lines);
    EXPECT_EQ(low.size, high.size);
    ASSERT_FALSE(low.bitmaps.empty());
    ASSERT_EQ(high.bitmaps.size(), low.bitmaps.size());
    EXPECT_GT(high.bitmaps.front().width, low.bitmaps.front().width);
    EXPECT_GT(high.bitmaps.front().height, low.bitmaps.front().height);
    EXPECT_TRUE(std::ranges::any_of(high.bitmaps.front().coverage,
                                    [](auto alpha)
                                    {
                                        return alpha > 0 && alpha < 255;
                                    }));
    request.wrap = false;
    const auto flat = shape(request);
    ASSERT_NE(flat.value_if(), nullptr);
    EXPECT_EQ(flat.value_if()->lines, 1U);
}

/// @brief Windows chooses fallback families for missing glyphs and shapes RTL runs visually.
TEST(native_text, ShapesLatinCombiningMarksAndArabicWithFallback)
{
    const auto latin_result =
        shape({.text = "A\xcc\x81", .family = "Atlas deliberately unavailable font"});
    ASSERT_NE(latin_result.value_if(), nullptr);
    const auto& latin = *latin_result.value_if();
    EXPECT_TRUE(latin.family_substituted);
    EXPECT_EQ(latin.missing_glyphs, 0U);
    EXPECT_EQ(latin.glyphs.size(), 1U);
    const auto mixed_result =
        shape({.text = "HUD \xd8\xb3\xd9\x84\xd8\xa7\xd9\x85", .family = "Consolas"});
    ASSERT_NE(mixed_result.value_if(), nullptr);
    const auto& mixed = *mixed_result.value_if();
    EXPECT_EQ(mixed.missing_glyphs, 0U);
    EXPECT_GE(mixed.faces, 2U);
    EXPECT_GT(mixed.glyphs.size(), 3U);
    const auto rtl_result =
        shape({.text = "\xd8\xb3\xd9\x84\xd8\xa7\xd9\x85", .width = 150, .right_to_left = true});
    ASSERT_NE(rtl_result.value_if(), nullptr);
    const auto& rtl = *rtl_result.value_if();
    ASSERT_GE(rtl.glyphs.size(), 2U);
    EXPECT_GT(rtl.glyphs.front().bounds.x, rtl.glyphs.back().bounds.x);
    EXPECT_EQ(rtl.missing_glyphs, 0U);
}

/// @brief Reject invalid source instead of replacing bytes silently.
TEST(native_text, RejectsInvalidUtf8AndHonorsExplicitLineBreaks)
{
    const auto invalid = shape({.text = "\xff"});
    ASSERT_NE(invalid.error_if(), nullptr);
    EXPECT_EQ(invalid.error_if()->code, text_errc::encoding);
    const auto split = shape({.text = "First\nSecond"});
    ASSERT_NE(split.value_if(), nullptr);
    EXPECT_EQ(split.value_if()->lines, 2U);
}
} // namespace atlas::ui_text::tests

/// @brief Styled text uses an available fallback and preserves paragraph alignment.
TEST(text_box_layout, ShapesFallbackAndAlignment)
{
    atlas::ui_text::text_request request{
        .text = "Atlas", .family = "Atlas absent family", .width = 300};
    request.font_bytes = "invalid font";
    request.fallback = "Arial";
    request.weight = 700;
    request.italic = true;
    request.underline = true;
    request.alignment = atlas::ui::paragraph_alignment::end;
    auto result = atlas::ui_text::shape(request);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value_if()->family_substituted);
    ASSERT_FALSE(result.value_if()->glyphs.empty());
    EXPECT_GT(result.value_if()->glyphs.front().bounds.x, 100);
}

/// @brief DirectWrite resolves UTF-8 selection offsets against wrapped UTF-16 layout.
TEST(text_box_layout, PositionsSelectionAndCaret)
{
    atlas::ui::text_box field{{.value = "A🙂\ntext", .multiline = true, .wrap = true}};
    field.key(atlas::input::key::a, false, true);
    const auto layout = atlas::ui_text::shape_text_box(field, 100, 96, true);
    ASSERT_TRUE(layout.has_value());
    EXPECT_GE(layout.value_if()->lines, 2U);
    EXPECT_TRUE(layout.value_if()->caret);
    EXPECT_GE(layout.value_if()->selection.size(), 2U);
}

/// @brief Mixed runs share native wrapping and preserve individual colors in the atlas.
TEST(text_box_layout, MeasuresAndPaintsRichRuns)
{
    using namespace atlas;
    ui::text_box_options options{.value = "AA\nB", .multiline = true, .wrap = true};
    auto& rich = options.rich.emplace();
    rich.runs.push_back({1,
                         1,
                         {.family = "Absent Atlas family",
                          .fallback = "Arial",
                          .size = 44,
                          .underline = true,
                          .color = {1, 0, 0, 1}}});
    rich.paragraphs = {{ui::paragraph_alignment::start, 16}, {ui::paragraph_alignment::end, 0}};
    ui::text_box field{options};
    field.key(input::key::a, false, true);
    auto result = ui_text::shape_text_box(field, 200, 96, true);
    ASSERT_TRUE(result.has_value());
    const auto& label = *result.value_if();
    EXPECT_GT(label.size.height, 65);
    EXPECT_TRUE(label.family_substituted);
    ASSERT_TRUE(label.caret);
    EXPECT_GT(label.caret.value_or(ui::layout_rect{}).y, 50);
    EXPECT_GT(label.caret.value_or(ui::layout_rect{}).x, 180);
    EXPECT_GE(label.selection.size(), 2U);
    const auto atlas = ui_text::glyph_atlas::pack({&label, 1});
    ASSERT_TRUE(atlas.has_value());
    const auto painted = ui_text::glyph_quads(**atlas.value_if(), {0, {}, {0, 0, 200, 200}});
    ASSERT_TRUE(painted.has_value());
    const auto& quads = *painted.value_if();
    ASSERT_GE(quads.size(), 4U);
    EXPECT_EQ(quads.front().vertices.front().color[1], 1);
    EXPECT_EQ(quads[1].vertices.front().color[1], 0);
    EXPECT_GT(quads[1].bounds.height, quads.front().bounds.height);
}

/// @brief Hard breaks include blank lines and preedit uses the transient caret.
TEST(text_box_layout, WrapsRichTextAndPlacesTransientCaret)
{
    using namespace atlas;
    ui::text_box_options options{.value = "Hello world\n\n", .multiline = true, .wrap = true};
    auto& rich = options.rich.emplace();
    rich.runs.push_back({3, 5, {.size = 24, .italic = true}});
    rich.paragraphs = {
        {}, {ui::paragraph_alignment::start, 8}, {ui::paragraph_alignment::center, 0}};
    ui::text_box field{options};
    const auto wrapped = ui_text::shape_text_box(field, 50, 96, true);
    ASSERT_TRUE(wrapped.has_value());
    EXPECT_GT(wrapped.value_if()->lines, 3U);
    ASSERT_TRUE(wrapped.value_if()->caret);
    EXPECT_EQ(wrapped.value_if()->caret.value_or(ui::layout_rect{}).x, 25);
    field.key(input::key::a, false, true);
    ASSERT_TRUE(field.compose("日"));
    const auto composing = ui_text::shape_text_box(field, 100, 96, true);
    ASSERT_TRUE(composing.has_value());
    EXPECT_EQ(composing.value_if()->lines, 1U);
    EXPECT_TRUE(composing.value_if()->selection.empty());
    ASSERT_TRUE(composing.value_if()->caret);
    EXPECT_GT(composing.value_if()->caret.value_or(ui::layout_rect{}).x, 0);
    EXPECT_EQ(field.entry().value(), options.value);
}
