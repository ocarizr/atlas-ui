/** @file @brief Project palette inspector actions use accessible bounded controls and explicit
 * publication. */
#include "palette_panel.hpp"
#include <algorithm>
#include <gtest/gtest.h>

namespace atlas::editor::tests
{
/// @brief In-memory storage distinguishes saved sources from the active runtime context.
class palette_panel_test : public testing::Test
{
  protected:
    assets::asset_ref reference{{assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23"), 1},
                                assets::asset_type::palette}; ///< Stable fixture identity.
    std::shared_ptr<const ui::palette> saved;    ///< Last complete persisted definition.
    std::shared_ptr<const ui::palette> selected; ///< Explicit activation result.
    palette_panel panel{{[&]
                         {
                             return saved ? std::vector<palette_choice>{{reference, "custom.xml"}}
                                          : std::vector<palette_choice>{};
                         },
                         [&](auto)
                         {
                             return saved;
                         },
                         [&](auto, const auto& value, auto)
                         {
                             saved = ui::palette::try_compile(value.definition());
                             return reference;
                         },
                         [&](auto, auto value)
                         {
                             selected = std::move(value);
                             return true;
                         }}}; ///< Production inspector with isolated adapters.

    /// @brief Replace a complete hex draft and confirm through the portable keyboard path.
    void color(std::string_view value)
    {
        panel.execute("edit:color");
        std::vector<input::event> events;
        events.reserve(10 + value.size());
        for (unsigned i = 0; i < 9; ++i)
        {
            events.push_back(
                {.device = {1, input::device_kind::keyboard}, .control = 8, .value = {1, 0}});
        }

        for (const char c : value)
        {
            events.push_back(
                {.kind = input::event_kind::text_input, .control = static_cast<std::uint32_t>(c)});
        }

        events.push_back(
            {.device = {1, input::device_kind::keyboard}, .control = 13, .value = {1, 0}});
        EXPECT_TRUE(panel.input(events));
    }
};

/// @brief Save does not silently alter previews, and invalid text cannot replace a saved color.
TEST_F(palette_panel_test, EditsSavesAndExplicitlySelectsValidatedColors)
{
    panel.execute("toggle");
    panel.execute("new");
    color("#123456FF");
    panel.execute("save");
    if (!saved)
    {
        FAIL() << "Expected saved";
    }

    EXPECT_EQ(saved->definition().colors.front().value, ui_content::parse_color("#123456FF"));
    EXPECT_FALSE(selected);
    panel.execute("use");
    EXPECT_EQ(selected, saved);
    const auto previous = saved;
    color("invalid");
    panel.execute("save");
    EXPECT_EQ(saved, previous);
    panel.execute("toggle");
    EXPECT_FALSE(panel.visible);
}

/// @brief Every published row fits the inspector; page changes and browser opening remain
/// available.
TEST_F(palette_panel_test, PaginatesWithoutOverlappingOtherPanels)
{
    panel.execute("toggle");
    panel.execute("new");
    panel_plan plan;
    plan.inspector = {600, 50, 220, 260};
    panel.append(plan);
    ASSERT_FALSE(plan.controls.empty());
    for (const auto& control : plan.controls)
    {
        EXPECT_GE(control.bounds.x, plan.inspector.x);
        EXPECT_GE(control.bounds.y, plan.inspector.y);
        EXPECT_LE(control.bounds.y + control.bounds.height,
                  plan.inspector.y + plan.inspector.height);
        EXPECT_EQ(control.action.kind, control_kind::project_palette);
    }

    panel.execute("page");
    plan.controls.clear();
    panel.append(plan);
    EXPECT_TRUE(std::ranges::any_of(plan.controls,
                                    [](const auto& row)
                                    {
                                        return row.action.target == "save";
                                    }));
    panel.execute("browse");
    plan.controls.clear();
    panel.append(plan);
    EXPECT_TRUE(std::ranges::any_of(plan.controls,
                                    [](const auto& row)
                                    {
                                        return row.action.target == "new";
                                    }));
}
} // namespace atlas::editor::tests
