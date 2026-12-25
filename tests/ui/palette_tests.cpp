/** @file @brief Complete semantic palettes preserve context compatibility and owner lifetime. */
#include <atlas/ui/palette.hpp>
#include <gtest/gtest.h>
#include <thread>

namespace atlas::ui::tests
{
/// @brief Resolve stable keys once; reordered declarations do not alter slot identities.
TEST(palette, CompatibleSelectionPreservesSlotsAndIndependentContexts)
{
    const auto light =
        palette::try_compile({"editor", {{"text", {0, 0, 0, 1}}, {"surface", {1, 1, 1, 1}}}});
    const auto dark =
        palette::try_compile({"editor", {{"surface", {0, 0, 0, 1}}, {"text", {1, 1, 1, 1}}}});
    ASSERT_TRUE(dark);
    palette_context chrome{light};
    palette_context preview{light};
    const auto slot = light->try_find("surface");
    ASSERT_TRUE(slot.has_value());
    EXPECT_TRUE(chrome.select(dark));
    EXPECT_EQ(dark->try_find("surface"), slot);
    const auto* selected = chrome.snapshot()->try_color(*slot);
    ASSERT_NE(selected, nullptr);
    EXPECT_EQ(*selected, (rgba{0, 0, 0, 1}));
    EXPECT_EQ(preview.snapshot(), light);
    EXPECT_EQ(chrome.revision(), 2);
    EXPECT_TRUE(chrome.select(dark));
    EXPECT_EQ(chrome.revision(), 2);
}

/// @brief Failed or partial replacements keep the last complete snapshot and revision.
TEST(palette, RejectsIncompatibleReplacementWithoutMutation)
{
    const auto valid = palette::try_compile({"editor", {{"surface", {1, 1, 1, 1}}}});
    palette_context context{valid};
    EXPECT_FALSE(context.select(palette::try_compile({"editor", {{"other", {0, 0, 0, 1}}}})));
    EXPECT_FALSE(context.select(palette::try_compile({"preview", {{"surface", {0, 0, 0, 1}}}})));
    EXPECT_FALSE(context.select({}));
    palette_context empty{{}};
    EXPECT_FALSE(empty.snapshot());
    EXPECT_EQ(empty.revision(), 0U);
    EXPECT_FALSE(empty.select(valid));
    EXPECT_EQ(context.snapshot(), valid);
    EXPECT_EQ(context.revision(), 1);
    EXPECT_FALSE(valid->try_find("missing").has_value());
    EXPECT_EQ(valid->try_color(1), nullptr);
}

/// @brief Invalid definitions cannot enter any context, including nonfinite channel values.
TEST(palette, RejectsInvalidDefinitionsAndBudgetOverflow)
{
    EXPECT_FALSE(palette::try_compile({"editor", {}}));
    EXPECT_FALSE(palette::try_compile({"", {{"surface", {1, 1, 1, 1}}}}));
    EXPECT_FALSE(palette::try_compile({"editor", {{"bad key", {1, 1, 1, 1}}}}));
    EXPECT_FALSE(palette::try_compile({"editor", {{"surface", {2, 1, 1, 1}}}}));
    EXPECT_FALSE(
        palette::try_compile({"editor", {{"surface", {1, 1, 1, 1}}, {"surface", {0, 0, 0, 1}}}}));
    palette_definition many{"editor", {}};
    for (unsigned i = 0; i <= max_palette_colors; ++i)
    {
        many.colors.push_back({"color" + std::to_string(i), {1, 1, 1, 1}});
    }

    EXPECT_FALSE(palette::try_compile(many));
}

/// @brief A reader can retain immutable colors but cannot mutate the UI owner's context.
TEST(palette, RejectsForeignOwnerSelection)
{
    const auto value = palette::try_compile({"editor", {{"surface", {1, 1, 1, 1}}}});
    palette_context context{value};
    bool rejected = false;
    std::thread worker{[&]
                       {
                           rejected = !context.select(value);
                           EXPECT_FALSE(context.snapshot());
                           EXPECT_EQ(context.revision(), 0U);
                       }};
    worker.join();
    EXPECT_TRUE(rejected);
    EXPECT_EQ(context.snapshot(), value);
}
} // namespace atlas::ui::tests
