/** @file @brief Localized label metrics and native shaping invalidate retained UI correctly. */
#include <atlas/ui/layout_engine.hpp>
#include <atlas/ui_text/localized_label.hpp>
#include <atlas/ui_text/paint.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_text::tests
{
/// @brief A language publication refreshes retained glyphs and owner-applied layout metrics.
TEST(localized_label_test, updates_metrics_without_reconstructing_the_tree)
{
    auto parsed = localization::parse_xml(
        R"(<localization fallback="en"><language tag="en" direction="ltr"><string key="title">Hi</string></language><language tag="de" direction="ltr"><string key="title">A substantially wider label</string></language><language tag="ar" direction="rtl"><string key="title">إعدادات HUD</string></language></localization>)");
    ASSERT_NE(parsed.value_if(), nullptr);
    auto created = localization::context::create(std::move(*parsed.value_if()));
    ASSERT_NE(created.value_if(), nullptr);
    auto source = std::move(*created.value_if());
    const auto key = source->key("title");
    ASSERT_NE(key.value_if(), nullptr);
    auto prepared =
        localized_label::create(*source, *key.value_if(), {.text = {}, .family = "Consolas"});
    ASSERT_NE(prepared.value_if(), nullptr);
    auto& label = **prepared.value_if();
    ui::element_tree tree;
    const auto element = tree.create();
    ASSERT_TRUE(label.apply_metrics(tree, element).has_value());
    const auto before = tree.layout(element).intrinsic;
    tree.acknowledge(element);
    ASSERT_TRUE(label.apply_metrics(tree, element).has_value());
    EXPECT_FALSE(tree.dirty(element).layout);
    auto retained = label.snapshot();
    ASSERT_TRUE(source->select("de").has_value());
    EXPECT_FALSE(tree.dirty(element).layout);
    ASSERT_TRUE(label.apply_metrics(tree, element).has_value());
    EXPECT_TRUE(tree.dirty(element).layout);
    EXPECT_GT(tree.layout(element).intrinsic.width, before.width);
    EXPECT_EQ(tree.size(), 1U);
    EXPECT_EQ(retained->content.text, "Hi");
    ASSERT_TRUE(source->select("ar").has_value());
    EXPECT_EQ(label.snapshot()->content.direction, localization::text_direction::right_to_left);
    EXPECT_EQ(label.snapshot()->layout.missing_glyphs, 0U);
    EXPECT_GT(label.snapshot()->layout.faces, 1U);
}

/// @brief Failed refresh keeps the previous label, and owner/token teardown is independent.
TEST(localized_label_test, preserves_layout_on_bad_count_and_outlives_context)
{
    auto parsed = localization::parse_xml(
        R"(<localization fallback="en"><language tag="en" direction="ltr"><plural key="items"><form category="one">One item</form><form category="other">Many items</form></plural></language></localization>)");
    ASSERT_NE(parsed.value_if(), nullptr);
    auto created = localization::context::create(std::move(*parsed.value_if()));
    ASSERT_NE(created.value_if(), nullptr);
    auto source = std::move(*created.value_if());
    const auto key = source->key("items");
    ASSERT_NE(key.value_if(), nullptr);
    auto prepared = localized_label::create(*source, *key.value_if(), {}, 1);
    ASSERT_NE(prepared.value_if(), nullptr);
    auto& label = **prepared.value_if();
    const auto previous = label.snapshot();
    const auto render = [&label]
    {
        const auto snapshot = label.snapshot();
        const auto atlas = glyph_atlas::pack(std::span{&snapshot->layout, 1});
        if (!atlas.has_value())
        {
            ADD_FAILURE() << "Cannot pack localized label";
            return std::vector<ui::paint_quad>{};
        }

        auto glyphs = glyph_quads(
            **atlas.value_if(), {.origin = {}, .clip = {0, 0, 1024, 256}, .first_texture_key = 7});
        if (!glyphs.has_value())
        {
            ADD_FAILURE() << "Cannot position localized glyphs";
            return std::vector<ui::paint_quad>{};
        }

        return std::move(*glyphs.value_if());
    };
    const auto original = render();
    ASSERT_FALSE(original.empty());
    const auto rejected = label.set_count(*source, {});
    ASSERT_NE(rejected.error_if(), nullptr);
    EXPECT_EQ(rejected.error_if()->code, text_errc::localization);
    EXPECT_EQ(rejected.error_if()->status,
              static_cast<std::int32_t>(localization::catalog_errc::missing_count));
    EXPECT_EQ(label.snapshot(), previous);
    EXPECT_EQ(render(), original);
    ASSERT_TRUE(label.set_count(*source, 2).has_value());
    EXPECT_NE(render(), original);
    EXPECT_EQ(label.snapshot()->content.text, "Many items");
    source.reset();
    EXPECT_EQ(label.snapshot()->content.text, "Many items");
}
} // namespace atlas::ui_text::tests
