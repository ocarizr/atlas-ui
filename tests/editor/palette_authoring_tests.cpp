/** @file @brief Palette authoring uses validated XML values and explicit saved preview selection.
 */
#include "editor_theme.hpp"
#include "palette_authoring.hpp"
#include <gtest/gtest.h>

namespace atlas::editor::tests
{
/// @brief Fault-injectable owner callbacks retain no editor, filesystem or worker state.
class palette_authoring_test : public testing::Test
{
  protected:
    assets::asset_ref id{assets::parse_id("018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000001"),
                         assets::asset_type::palette};                ///< Stable source identity.
    std::shared_ptr<const ui::palette> saved = editor_preset("dark"); ///< Durable mock bytes.
    std::shared_ptr<const ui::palette> selected; ///< Last explicitly activated preview.
    bool fail_save = false;                      ///< Atomic persistence fault.
    bool fail_select = false;                    ///< Preview/configuration validation fault.
    palette_authoring editor{{[&]
                              {
                                  return std::vector<palette_choice>{{id, "custom.xml"}};
                              },
                              [&](auto source)
                              {
                                  if (source != id)
                                  {
                                      return std::shared_ptr<const ui::palette>{};
                                  }

                                  return saved;
                              },
                              [&](std::string_view, const ui::palette& value, auto)
                              {
                                  if (fail_save)
                                  {
                                      return std::optional<assets::asset_ref>{};
                                  }

                                  saved = ui::palette::try_compile(value.definition());
                                  return std::optional{id};
                              },
                              [&](auto, auto value)
                              {
                                  if (fail_select)
                                  {
                                      return false;
                                  }

                                  selected = std::move(value);
                                  return true;
                              }}}; ///< Production authoring state over deterministic storage.
};

/// @brief Saving a draft never changes the live preview until explicit Use succeeds.
TEST_F(palette_authoring_test, CreatesEditsSavesAndSelectsIndependentProjectColors)
{
    editor.create();
    auto definition = editor.definition();
    definition.contract = "project.custom";
    definition.colors.push_back({"primary", {1, 0, 0, 1}});
    ASSERT_TRUE(editor.replace(std::move(definition)));
    EXPECT_FALSE(editor.use());
    editor.save("custom");
    EXPECT_FALSE(selected);
    EXPECT_FALSE(editor.dirty());
    editor.use();
    if (!selected)
    {
        FAIL() << "Expected selected";
    }

    EXPECT_EQ(selected->definition().contract, "project.custom");
    EXPECT_EQ(*selected->try_color(*selected->try_find("primary")), (ui::rgba{1, 0, 0, 1}));
    editor.open(id);
    EXPECT_FALSE(editor.dirty());
    EXPECT_EQ(editor.definition().contract, "project.custom");
}

/// @brief A failed save or selection retains the draft and the last accepted live preview.
TEST_F(palette_authoring_test, FailuresPreserveSavedAndSelectedState)
{
    editor.open(id);
    editor.use();
    const auto previous = selected;
    auto definition = editor.definition();
    definition.colors.front().value = {1, 0, 0, 1};
    ASSERT_TRUE(editor.replace(definition));
    fail_save = true;
    EXPECT_FALSE(editor.save("custom"));
    EXPECT_TRUE(editor.dirty());
    EXPECT_EQ(selected, previous);
    fail_save = false;
    editor.save("custom");
    fail_select = true;
    EXPECT_FALSE(editor.use());
    EXPECT_EQ(selected, previous);
    EXPECT_FALSE(editor.dirty());
}

/// @brief Invalid duplicate keys and absent catalog identities cannot replace staged authoring.
TEST_F(palette_authoring_test, RejectsInvalidEditsWithoutDiscardingTheDraft)
{
    editor.create();
    const auto contract = editor.definition().contract;
    auto invalid = editor.definition();
    invalid.colors.push_back(invalid.colors.front());
    EXPECT_FALSE(editor.replace(std::move(invalid)));
    auto missing = id;
    ++missing.id.local;
    EXPECT_FALSE(editor.open(missing));
    EXPECT_EQ(editor.definition().contract, contract);
    EXPECT_TRUE(editor.dirty());
}
} // namespace atlas::editor::tests
