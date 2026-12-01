/** @file @brief Editor extensions consume only semantic chrome colors, including scripted writes.
 */
#include "document_session.hpp"
#include "editor_theme.hpp"
#include "tool_palette.hpp"
#include <gtest/gtest.h>

namespace atlas::editor::tests
{
/// @brief Literal fallback values do not bypass an explicit editor semantic binding.
TEST(tool_palette, RejectsLiteralChromeButAcceptsSemanticFallbacks)
{
    auto source = new_document();
    const auto palette = editor_preset("dark");
    EXPECT_THROW(validate_tool_palette(source, *palette), std::invalid_argument);
    source.elements.back().color_key = "control";
    EXPECT_NO_THROW(validate_tool_palette(source, *palette));
    source.elements.back().color_key = "project-only";
    EXPECT_THROW(validate_tool_palette(source, *palette), std::out_of_range);
}

/// @brief Owner validation rejects an entire material-color batch before any writes are applied.
TEST(tool_palette, RejectsMaterialColorCommandsAndPreservesNonColorEffects)
{
    ui::element_tree tree;
    const auto target = tree.create();
    auto& commands = tree.commands();
    commands.begin_frame(1);
    commands.set(target, ui::property::material_red, .5f, 1);
    EXPECT_THROW(validate_tool_palette_commands(commands.seal()), std::invalid_argument);
    commands.begin_frame(2);
    commands.set(target, ui::property::opacity, .5f, 1);
    commands.set(target, ui::property::translate_x, 25.f, 1);
    EXPECT_NO_THROW(validate_tool_palette_commands(commands.seal()));
    EXPECT_FLOAT_EQ(tree.requested(target).opacity, 1.f);
}
} // namespace atlas::editor::tests
