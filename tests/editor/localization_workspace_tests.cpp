#include "localization_document.hpp"
#include <gtest/gtest.h>

namespace atlas::editor
{
namespace
{
constexpr auto strings = R"(<localization fallback="en">
  <language tag="en" direction="ltr">
    <string key="title">Settings</string>
    <plural key="items"><form category="one">One</form><form category="other">Many</form></plural>
  </language>
  <language tag="ar" direction="rtl"><string key="title"/></language>
  <language tag="ar-eg" direction="rtl"/>
</localization>)";

TEST(localization_workspace, separates_authored_empty_parent_and_source)
{
    localization_document document{strings};
    EXPECT_FALSE(document.authored("ar-eg", "title"));
    ASSERT_NE(document.authored("ar", "title"), nullptr);
    EXPECT_EQ(document.authored("ar", "title")->text, "");
    const auto parent = document.resolve("ar-eg", "title", localization::plural_category::other);
    EXPECT_EQ(parent.locale, "ar");
    EXPECT_EQ(parent.direction, localization::text_direction::right_to_left);
    EXPECT_TRUE(parent.text.empty());
    const auto source = document.resolve("ar-eg", "items", localization::plural_category::one);
    EXPECT_EQ(source.locale, "en");
    EXPECT_EQ(source.text, "One");
}

TEST(localization_workspace, preserves_multiline_unicode_and_independent_history)
{
    localization_document document{strings};
    constexpr auto translation = "\u0625\u0639\u062f\u0627\u062f\u0627\u062a\n\n< & >";
    document.edit("ar", "title", {}, translation);
    EXPECT_TRUE(document.dirty());
    const localization_document reopened{document.xml()};
    ASSERT_NE(reopened.authored("ar", "title"), nullptr);
    EXPECT_EQ(reopened.authored("ar", "title")->text, translation);
    document.mark_saved();
    EXPECT_FALSE(document.dirty());
    document.undo();
    EXPECT_TRUE(document.dirty());
    EXPECT_EQ(document.authored("ar", "title")->text, "");
    document.redo();
    EXPECT_FALSE(document.dirty());
}

TEST(localization_workspace, validates_key_ownership_and_preserves_edits_on_failed_reload)
{
    localization_document document{strings};
    document.edit("ar", "items", localization::plural_category::few, "Few");
    EXPECT_THROW(document.edit("ar", "unknown", {}, "Invalid"), std::invalid_argument);
    EXPECT_THROW(document.edit("ar-bad!", "title", {}, "Invalid"), std::invalid_argument);
    EXPECT_THROW(document.replace_source("<localization/>"), std::invalid_argument);
    EXPECT_THROW(document.replace_source(R"(<localization fallback="en"><language tag="en"
        direction="ltr"><string key="title"/><string key="title"/></language></localization>)"),
                 std::invalid_argument);
    EXPECT_TRUE(document.dirty());
    EXPECT_EQ(document.resolve("ar", "items", localization::plural_category::few).text, "Few");
    EXPECT_EQ(document.resolve("ar", "items", localization::plural_category::many).text, "Many");
    document.undo();
    EXPECT_EQ(document.authored("ar", "items"), nullptr);
}
} // namespace
} // namespace atlas::editor
