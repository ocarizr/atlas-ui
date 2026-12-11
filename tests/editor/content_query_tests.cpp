/** @file @brief Content Browser query equivalence and resource limits. */
#include "content_query.hpp"
#include <gtest/gtest.h>

namespace atlas::editor::tests
{
/// @brief Verify that typed terms and checkbox toggles produce the same selection.
TEST(content_query_test, TypedAndCheckboxFiltersShareSelection)
{
    using enum assets::asset_type;
    const auto typed = parse_content_query("type:texture type:shader name:\"Main Button\"");
    const auto name_only = parse_content_query(typed.with_type_toggled(texture));
    const auto toggled = parse_content_query(name_only.with_type_toggled(texture));
    EXPECT_EQ(toggled.types, typed.types);
    EXPECT_TRUE(toggled.matches(texture, "main button.png"));
    EXPECT_TRUE(toggled.matches(shader, "Main Button.hlsl"));
    EXPECT_FALSE(toggled.matches(material, "Main Button.xml"));
    EXPECT_FALSE(toggled.matches(texture, "background.png"));
    EXPECT_TRUE(parse_content_query("").matches(palette, "theme.xml"));
}

/// @brief Interpret glob or regex syntax only when expressly requested.
TEST(content_query_test, NameSearchOnlyInterpretsExplicitPatterns)
{
    using enum assets::asset_type;
    EXPECT_FALSE(parse_content_query("button*").matches(texture, "button_glow.png"));
    EXPECT_TRUE(
        parse_content_query("name-glob:button*glow.png").matches(texture, "Button_glow.png"));
    EXPECT_TRUE(
        parse_content_query("name-regex:^button.*glow\\.png$").matches(texture, "button_glow.png"));
    EXPECT_FALSE(parse_content_query("name-glob:button?.png").matches(texture, "button12.png"));
}

/// @brief Report malformed queries and bound nested regex repetitions.
TEST(content_query_test, InvalidQueriesAndExpensivePatterns)
{
    using enum assets::asset_type;
    EXPECT_TRUE(parse_content_query("name-regex:[").error.starts_with("Invalid search pattern"));
    EXPECT_EQ(parse_content_query("name:\"open").error, "Unclosed quoted search value");
    EXPECT_EQ(parse_content_query("type:unknown").error, "Unknown asset type: unknown");
    EXPECT_EQ(parse_content_query(std::string(513, 'a')).error,
              "Search is limited to 512 UTF-8 bytes");
    const auto regex = parse_content_query("name-regex:^(a+)+b$");
    EXPECT_FALSE(regex.matches(texture, std::string(512, 'a')));
}

/// @brief Keep matching inside complete folder boundaries.
TEST(content_query_test, FolderScopeUsesComponentBoundaries)
{
    EXPECT_TRUE(content_in_folder("Buttons/large/icon.png", "buttons"));
    EXPECT_FALSE(content_in_folder("buttons_alt/icon.png", "buttons"));
    EXPECT_TRUE(content_in_folder("icon.png", ""));
}
} // namespace atlas::editor::tests
