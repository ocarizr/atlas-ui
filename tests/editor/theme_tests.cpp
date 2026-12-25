/** @file @brief Editor presets, strict preference serialization and failure-safe customization. */
#include "document_session.hpp"
#include "editor_theme.hpp"
#include <gtest/gtest.h>
#include <type_traits>

namespace atlas::editor::tests
{
static_assert(std::is_nothrow_move_constructible_v<theme_preferences>,
              "Preference ownership must transfer without allocating after persistence");
static_assert(std::is_nothrow_move_assignable_v<theme_preferences>,
              "Preference publication must not fail after persistence succeeds");

/// @brief Keep text readable against selected tabs and rows in the default light theme.
TEST(editor_theme, LightSelectionKeepsLabelContrast)
{
    const auto palette = editor_preset("light");
    const auto luminance = [](ui::rgba color)
    {
        return 0.2126F * color[0] + 0.7152F * color[1] + 0.0722F * color[2];
    };
    const auto text = luminance(*palette->try_color(*palette->try_find("text")));
    const auto accent = luminance(*palette->try_color(*palette->try_find("accent")));
    EXPECT_GE((accent + 0.05F) / (text + 0.05F), 4.5F);
}

/// @brief An invalid native candidate cannot persist or replace accepted preferences.
TEST(editor_theme, DuplicateNativeOverridesDoNotPersistOrPublish)
{
    editor_theme theme;
    const auto before = theme.context()->snapshot();
    unsigned saves = 0;
    theme.persist(
        [&](std::string_view)
        {
            ++saves;
            return true;
        });
    const theme_preferences duplicate{"dark", {{"accent", "#000000FF"}, {"accent", "#FFFFFFFF"}}};
    EXPECT_FALSE(theme.configure(duplicate));
    EXPECT_TRUE(write_theme_preferences(duplicate).empty());
    EXPECT_EQ(saves, 0);
    EXPECT_EQ(theme.context()->snapshot(), before);
    EXPECT_TRUE(theme.preferences().overrides.empty());
}

/// @brief Serialized YAML stays canonical regardless of native override declaration order.
TEST(editor_theme, CanonicalPreferencesDoNotDependOnOverrideOrder)
{
    const theme_preferences first{"light", {{"text", "#010203FF"}, {"accent", "#123456FF"}}};
    const theme_preferences second{"light", {{"accent", "#123456FF"}, {"text", "#010203FF"}}};
    EXPECT_EQ(write_theme_preferences(first), write_theme_preferences(second));
    const auto restored = parse_theme_preferences(write_theme_preferences(first));
    if (!restored)
    {
        FAIL() << "Expected restored";
    }

    ASSERT_EQ(restored->overrides.size(), 2);
    EXPECT_EQ(restored->overrides.front().key, "accent");
}

/// @brief Semantic source edits preserve literal data, undo history and failure atomicity.
TEST(editor_theme, AuthoredColorReferenceUsesOneValidatedUndoTransaction)
{
    jobs::job_system workers{1};
    streaming::catalog_streamer storage{
        workers,
        assets::catalog::compile({assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23")}),
        {}};
    const auto palette = std::make_shared<ui::palette_context>(editor_preset("dark"));
    document_session session{new_document(), {.storage = storage, .palette = palette}};
    session.select("element_0");
    EXPECT_TRUE(session.set_color_key("accent"));
    EXPECT_EQ(session.document().elements.back().color_key, "accent");
    const auto revision = session.revision_id();
    EXPECT_FALSE(session.set_color_key("missing"));
    EXPECT_FALSE(session.set_color_key("accent", true));
    EXPECT_EQ(session.revision_id(), revision);
    EXPECT_TRUE(session.undo());
    EXPECT_TRUE(session.document().elements.back().color_key.empty());
    EXPECT_TRUE(session.redo());
    EXPECT_EQ(session.document().elements.back().color_key, "accent");
}

/// @brief YAML selection/overrides survive restart; presets remain immutable and preview separate.
TEST(editor_theme, RoundTripsCustomSwatchesAndReset)
{
    editor_theme chrome;
    editor_theme preview;
    chrome.configure({"light", {{"accent", "#123456FF"}}});
    const auto yaml = write_theme_preferences(chrome.preferences());
    editor_theme restored;
    const auto parsed = parse_theme_preferences(yaml);
    if (!parsed)
    {
        FAIL() << "Expected parsed";
    }

    ASSERT_TRUE(restored.configure(*parsed));
    const auto key = chrome.context()->snapshot()->try_find("accent");
    if (!key)
    {
        FAIL() << "Expected key";
    }

    const auto slot = *key;
    EXPECT_EQ(*restored.context()->snapshot()->try_color(slot),
              ui_content::parse_color("#123456FF"));
    EXPECT_NE(*preview.context()->snapshot()->try_color(slot),
              *restored.context()->snapshot()->try_color(slot));
    chrome.configure({"light", {}});
    EXPECT_EQ(*chrome.context()->snapshot()->try_color(slot),
              *editor_preset("light")->try_color(slot));
}

/// @brief A persistence failure must not change colors, selected preset or accepted preferences.
TEST(editor_theme, FailedSavePreservesSelectionAndOverrides)
{
    editor_theme theme;
    const auto before = theme.context()->snapshot();
    theme.persist(
        [](std::string_view)
        {
            return false;
        });
    EXPECT_FALSE(theme.configure({"light", {}}));
    EXPECT_EQ(theme.context()->snapshot(), before);
    EXPECT_EQ(theme.preferences().preset, "dark");
    EXPECT_FALSE(theme.configure({"dark", {{"unknown", "#000000FF"}}}));
    EXPECT_EQ(theme.context()->snapshot(), before);
}

/// @brief Invalid schema, aliases, duplicates and incompatible keys never silently coerce data.
class theme_yaml_failure : public testing::TestWithParam<const char*>
{
};

/// @brief Reject malformed preferences rather than accepting a partially applied theme.
TEST_P(theme_yaml_failure, RejectsInvalidPreferences)
{
    EXPECT_FALSE(parse_theme_preferences(GetParam()));
}

INSTANTIATE_TEST_SUITE_P(
    StrictPreferences, theme_yaml_failure,
    testing::Values(
        "version: 2\npreset: dark\n", "version: 1\npreset: missing\n",
        "version: 1\npreset: dark\npreset: light\n", "version: 1\npreset: dark\nunknown: 1\n",
        "version: 1\npreset: dark\noverrides: {accent: bad}\n",
        "version: 1\npreset: dark\noverrides: {missing: '#000000FF'}\n",
        "version: 1\npreset: dark\noverrides: {accent: '#000000FF', accent: '#FFFFFFFF'}\n"));
} // namespace atlas::editor::tests
