/** @file @brief Timeline editing, scrolling and themed markers. */
#include "animation_panel.hpp"
#include "workspace_shell_test.hpp"

namespace atlas::editor::tests
{
/// @brief Keep the ruler and key markers distinct from dark and light panel surfaces.
TEST_F(workspace_shell_test, CompactTimelineUsesThemeRolesForItsPlayheadAndKeys)
{
    using namespace std::chrono_literals;
    auto& session = documents.active();
    session.edit_animations(
        [](auto& clips)
        {
            clips.push_back(
                {"fade",
                 "Fade",
                 {1s, {{"element_0", ui::property::opacity, {{0ms, 0.F}, {1s, 1.F}}}}}});
        });
    animation_panel timeline;
    panel_plan plan;
    timeline.append(plan, {0, 0, 462, 100}, session);
    const auto item = [&](std::string_view action)
    {
        return std::ranges::find_if(plan.controls,
                                    [&](const auto& control)
                                    {
                                        return control.action.target == action;
                                    });
    };
    ASSERT_NE(item("new"), plan.controls.end());
    EXPECT_GE(item("new")->bounds.width, 48.F);
    ASSERT_NE(item("clip/fade"), plan.controls.end());
    EXPECT_EQ(item("clip/fade")->color_key, "accent");
    ASSERT_NE(item("key/0/1"), plan.controls.end());
    EXPECT_EQ(item("key/0/1")->color_key, "muted_text");
    EXPECT_TRUE(std::ranges::any_of(plan.controls,
                                    [](const auto& part)
                                    {
                                        return part.action.kind == control_kind::none &&
                                               part.color_key == "accent" &&
                                               part.bounds.height > 21.F;
                                    }));
}

/// @brief Author and preview keys through the actual workspace controls.
TEST_F(workspace_shell_test, TimelineAuthorsKeysAndKeepsTheActiveWidgetPlayhead)
{
    documents.active().select("element_0");
    frame();
    invoke("Maximize");
    invoke("+ Clip");
    invoke("Tracks +");
    invoke("element_0 / Layout / width");
    invoke("element_0 / width");
    edit_field("Value 120.000000", U"200");
    invoke("Timeline");
    invoke("element_0 / width key 1");
    EXPECT_FLOAT_EQ(documents.active()
                        .preview()
                        .requested(documents.active().preview_element("element_0"))
                        .width,
                    200.F);
    EXPECT_FLOAT_EQ(documents.active().document().elements.back().requested.width, 120.F);
    ASSERT_EQ(documents.active().document().animations.front().clip.tracks.size(), 1u);

    invoke("Workspace");
    invoke("Accessibility");
    invoke("UI Designer");
    invoke("Timeline");
    EXPECT_TRUE(node("0 ms").enabled);
    invoke("first.xml *");
    EXPECT_FALSE(has_node("clip_1"));
    EXPECT_TRUE(documents.active().document().animations.empty());
    invoke("second.xml *");
    EXPECT_TRUE(node("clip_1").selected);
}

/// @brief Keep wheel navigation within a dock with more tracks than visible rows.
TEST_F(workspace_shell_test, TimelineScrollRevealsTracksBeyondTheVisibleDock)
{
    using namespace std::chrono_literals;
    constexpr std::array properties{
        ui::property::width,         ui::property::height,       ui::property::opacity,
        ui::property::translate_x,   ui::property::translate_y,  ui::property::rotate,
        ui::property::scale_x,       ui::property::scale_y,      ui::property::margin_left,
        ui::property::margin_top,    ui::property::margin_right, ui::property::margin_bottom,
        ui::property::padding_left,  ui::property::padding_top,  ui::property::padding_right,
        ui::property::padding_bottom};
    auto& session = documents.active();
    session.edit_animations(
        [&](auto& clips)
        {
            auto& clip = clips.emplace_back("scroll", "Scroll", ui_content::animation_clip{1s, {}});
            for (const auto property : properties)
            {
                clip.clip.tracks.push_back({"root", property, {{0ms, 1.F}}});
            }
        });
    session.mark_saved();
    invoke("Maximize");
    invoke("Restore");
    EXPECT_FALSE(has_node("Events"));
    const auto bounds = node("root / width").bounds;
    input::event wheel{.kind = input::event_kind::pointer_scroll,
                       .device = {2, input::device_kind::pointer},
                       .control = input::pointer_control::wheel,
                       .value = {0, 3},
                       .position = {static_cast<float>(bounds.x + bounds.width / 2),
                                    static_cast<float>(bounds.y + bounds.height / 2)}};
    frame(std::span{&wheel, 1});
    EXPECT_TRUE(node("root / translate-x").enabled);
    wheel.value.y = static_cast<float>(properties.size());
    frame(std::span{&wheel, 1});
    EXPECT_TRUE(node("Events").enabled);
    EXPECT_FALSE(has_node("root / width"));
    EXPECT_FALSE(session.dirty());
}
} // namespace atlas::editor::tests
