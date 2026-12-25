/** @file @brief Draft provenance, Unicode persistence and independent history. */
#include "localization_document.hpp"
#include <gtest/gtest.h>

namespace atlas::editor
{
namespace
{
/// @brief Parent and fallback table fixture with an explicit empty target.
constexpr auto strings = R"(<localization fallback="en">
  <language tag="en" direction="ltr">
    <string key="title">Settings</string>
    <plural key="items"><form category="one">One</form><form category="other">Many</form></plural>
  </language>
  <language tag="ar" direction="rtl"><string key="title"/></language>
  <language tag="ar-eg" direction="rtl"/>
</localization>)";

/// @brief Report the specific rejection and do not borrow a temporary error.
void expect_rejection(const localization_change& change, localization_issue issue)
{
    ASSERT_NE(change.error_if(), nullptr);
    EXPECT_EQ(*change.error_if(), issue);
}

/// @brief An invalid initial collection must not expose an empty document.
TEST(localization_workspace, rejects_unusable_draft)
{
    EXPECT_FALSE(localization_document::open("<localization/>"));
}

/// @brief Preserve provenance when an empty parent supplies the value.
TEST(localization_workspace, separates_authored_empty_parent_and_source)
{
    auto draft = localization_document::open(strings);
    if (!draft)
    {
        FAIL() << "Unable to load localization document";
    }

    auto& document = *draft;
    EXPECT_EQ(document.language("missing"), nullptr);
    EXPECT_EQ(document.authored({"missing", "title"}), nullptr);
    EXPECT_FALSE(document.authored({"ar-eg", "title"}));
    ASSERT_NE(document.authored({"ar", "title"}), nullptr);
    EXPECT_EQ(document.authored({"ar", "title"})->text, "");
    const auto parent_text =
        document.resolve({"ar-eg", "title"}, localization::plural_category::other);
    ASSERT_NE(parent_text.value_if(), nullptr);
    const auto& parent = *parent_text.value_if();
    EXPECT_EQ(parent.locale, "ar");
    EXPECT_EQ(parent.direction, localization::text_direction::right_to_left);
    EXPECT_TRUE(parent.text.empty());
    const auto source_text =
        document.resolve({"ar-eg", "items"}, localization::plural_category::one);
    ASSERT_NE(source_text.value_if(), nullptr);
    const auto& source = *source_text.value_if();
    EXPECT_EQ(source.locale, "en");
    EXPECT_EQ(source.text, "One");
}

/// @brief Round trip multiline Unicode and retain an independent draft history.
TEST(localization_workspace, preserves_multiline_unicode_and_independent_history)
{
    auto draft = localization_document::open(strings);
    if (!draft)
    {
        FAIL() << "Unable to load localization document";
    }

    auto& document = *draft;
    constexpr auto translation = "\u0625\u0639\u062f\u0627\u062f\u0627\u062a\n\n< & >";
    ASSERT_TRUE(document.edit({"ar", "title"}, {}, translation).has_value());
    EXPECT_TRUE(document.dirty());
    const auto xml = document.xml();
    ASSERT_NE(xml.value_if(), nullptr);
    const auto reopened = localization_document::open(*xml.value_if());
    if (!reopened)
    {
        FAIL() << "Unable to load localization document";
    }

    ASSERT_NE(reopened->authored({"ar", "title"}), nullptr);
    EXPECT_EQ(reopened->authored({"ar", "title"})->text, translation);
    document.mark_saved();
    EXPECT_FALSE(document.dirty());
    document.undo();
    EXPECT_TRUE(document.dirty());
    EXPECT_EQ(document.authored({"ar", "title"})->text, "");
    document.redo();
    EXPECT_FALSE(document.dirty());
}

/// @brief Reject invalid source replacements without dropping earlier edits.
TEST(localization_workspace, validates_key_ownership_and_preserves_edits_on_failed_reload)
{
    auto draft = localization_document::open(strings);
    if (!draft)
    {
        FAIL() << "Unable to load localization document";
    }

    auto& document = *draft;
    ASSERT_TRUE(
        document.edit({"ar", "items"}, localization::plural_category::other, "Many").has_value());
    ASSERT_TRUE(
        document.edit({"ar", "items"}, localization::plural_category::few, "Few").has_value());
    expect_rejection(document.edit({"ar", "unknown"}, {}, "Invalid"),
                     localization_issue::unknown_key);
    expect_rejection(document.edit({"ar-bad!", "title"}, {}, "Invalid"),
                     localization_issue::unknown_locale);
    expect_rejection(document.replace_source("<localization/>"), localization_issue::invalid_table);
    expect_rejection(document.replace_source(R"(<localization fallback="en"><language tag="en"
        direction="ltr"><string key="title"/><string key="title"/></language></localization>)"),
                     localization_issue::invalid_table);
    EXPECT_TRUE(document.dirty());
    const auto few = document.resolve({"ar", "items"}, localization::plural_category::few);
    ASSERT_NE(few.value_if(), nullptr);
    EXPECT_EQ(few.value_if()->text, "Few");
    const auto many = document.resolve({"ar", "items"}, localization::plural_category::many);
    ASSERT_NE(many.value_if(), nullptr);
    EXPECT_EQ(many.value_if()->text, "Many");
    document.undo();
    document.undo();
    EXPECT_EQ(document.authored({"ar", "items"}), nullptr);
}

/// @brief Missing plural translations never acquire source text as authored target text.
TEST(localization_workspace, requires_an_authored_other_before_optional_target_forms)
{
    auto draft = localization_document::open(strings);
    if (!draft)
    {
        FAIL() << "Unable to load localization document";
    }

    auto& document = *draft;
    expect_rejection(document.edit({"ar", "items"}, localization::plural_category::few, "Few"),
                     localization_issue::missing_other);
    EXPECT_FALSE(document.dirty());
    EXPECT_EQ(document.authored({"ar", "items"}), nullptr);
    const auto few = document.resolve({"ar", "items"}, localization::plural_category::few);
    ASSERT_NE(few.value_if(), nullptr);
    EXPECT_EQ(few.value_if()->locale, "en");
}
} // namespace
} // namespace atlas::editor
