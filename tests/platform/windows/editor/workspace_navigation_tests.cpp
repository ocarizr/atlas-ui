/** @file @brief Keyboard routing, layout and dock persistence. */
#include "workspace_shell_test.hpp"

namespace atlas::editor::tests
{
/// @brief Keyboard traversal and activation work without a pointer or assistive invoke.
TEST_F(workspace_shell_test, TraversesRibbonWithKeyboardAndSkipsUnavailableCommands)
{
    EXPECT_FALSE(node("Play").enabled);
    EXPECT_FALSE(channel->request({node("Play").id, accessibility::action::invoke}));
    EXPECT_FALSE(node("Undo second.xml").enabled);
    key(input::key::tab);
    EXPECT_TRUE(node("Save second.xml").focused);
    key(input::key::tab);
    EXPECT_TRUE(node("File").focused);
    key(input::key::tab);
    EXPECT_TRUE(node("Project").focused);
    key(input::key::tab);
    key(input::key::tab);
    EXPECT_TRUE(node("Workspace").focused);
    key(input::key::enter);
    EXPECT_TRUE(node("Workspace").selected);
    key(input::key::tab);
    key(input::key::tab);
    key(input::key::tab);
    EXPECT_TRUE(node("UI Designer").focused);
    key(input::key::tab);
    EXPECT_TRUE(node("ViewModels").focused);
    key(input::key::enter);
    EXPECT_TRUE(node("ViewModels").selected);
    EXPECT_EQ(documents.active_id(), second);
}

/// @brief The initial window size keeps inspector edit controls clear of its tool launchers.
TEST_F(workspace_shell_test, CompactInspectorKeepsEditingAndToolControlsSeparate)
{
    state = {960, 540, 1};
    frame();
    const auto width = node("Width (dp): auto").bounds;
    const auto visibility = node("Visible").bounds;
    const auto generation = node("Item generation...").bounds;
    EXPECT_LE(width.y + width.height, generation.y);
    EXPECT_LE(visibility.y + visibility.height, generation.y);

    invoke("Item generation...");
    EXPECT_TRUE(node("Item generation | Back").enabled);
    const auto details = channel->read();
    EXPECT_EQ(std::ranges::find(details->nodes(), "Width (dp): auto", &accessibility::node::name),
              details->nodes().end());
}

/// @brief A failed preference write cannot publish a partial layout or touch source history.
TEST_F(workspace_shell_test, PersistsAndResetsDocksAcrossDisplayChanges)
{
    invoke("View");
    const auto initial = node("Inspector").bounds;
    const input::input_value splitter{static_cast<float>(initial.x + initial.width / 2),
                                      static_cast<float>(initial.y + initial.height / 2)};
    const input::input_value wider{splitter.x - 64, splitter.y};
    const input::event press{.device = {1, input::device_kind::pointer},
                             .control = input::pointer_control::primary,
                             .value = {1, 0},
                             .position = splitter};
    const input::event release{
        .device = press.device, .control = input::pointer_control::primary, .position = wider};
    const input::event cancel{.kind = input::event_kind::pointer_cancel, .device = press.device};
    const auto before_drag = preferences;
    frame(std::span{&press, 1});
    frame(std::span{&cancel, 1});
    frame(std::span{&release, 1});
    EXPECT_EQ(preferences, before_drag);
    EXPECT_EQ(node("Inspector").bounds, initial);
    frame(std::span{&press, 1});
    frame(std::span{&release, 1});
    EXPECT_LT(node("Inspector").bounds.x, initial.x);
    const auto parsed_preferences = parse_workspace_preferences(preferences);
    if (!parsed_preferences)
    {
        FAIL() << "Expected parsed preferences";
    }

    EXPECT_GT(parsed_preferences->docks[0].fractions[1], dock_preferences{}.fractions[1]);
    invoke("Restore default layout");

    const auto before = preferences;
    reject_preferences = true;
    invoke("Hide Inspector");
    EXPECT_EQ(node("Inspector").bounds, initial);
    EXPECT_EQ(preferences, before);
    reject_preferences = false;
    invoke("Hide Inspector");
    const auto restored = parse_workspace_preferences(preferences);
    if (!restored)
    {
        FAIL() << "Expected restored";
    }

    const auto& hidden = *restored;
    EXPECT_TRUE(hidden.docks[0].collapsed(workspace_dock::inspector));
    EXPECT_FALSE(hidden.docks[4].collapsed(workspace_dock::inspector));
    EXPECT_EQ(node("Show Inspector").name, "Show Inspector");
    auto legacy_preferences = preferences;
    legacy_preferences.replace(legacy_preferences.find("version: 4"), 10, "version: 3");
    const auto ribbon = legacy_preferences.find("ribbon: 3");
    ASSERT_NE(ribbon, std::string::npos);
    legacy_preferences.replace(ribbon, std::string_view{"ribbon: 3"}.size(), "ribbon: 4");
    view->enable_workspace_shell(legacy_preferences,
                                 [&](std::string_view bytes)
                                 {
                                     preferences = bytes;
                                     return true;
                                 });
    state = {1920, 1350, 1.5F};
    frame();
    EXPECT_TRUE(node("View").selected);
    EXPECT_TRUE(node("Show Inspector").enabled);
    invoke("Restore default layout");
    const auto parsed_preferences_after_2 = parse_workspace_preferences(preferences);
    if (!parsed_preferences_after_2)
    {
        FAIL() << "Expected parsed preferences after 2";
    }

    EXPECT_EQ(parsed_preferences_after_2->docks[0], dock_preferences{});
    EXPECT_NEAR(node("Inspector").bounds.x, initial.x * 1.5, 1.0);

    invoke("Resize docks");
    const auto sizing = channel->read();
    const auto sizing_nodes = sizing->nodes();
    const auto grow =
        std::ranges::find(sizing_nodes, "Grow Inspector", &accessibility::node::description);
    ASSERT_NE(grow, sizing_nodes.end());
    ASSERT_TRUE(channel->request({grow->id, accessibility::action::focus}));
    frame();
    key(input::key::enter);
    const auto parsed_preferences_after_3 = parse_workspace_preferences(preferences);
    if (!parsed_preferences_after_3)
    {
        FAIL() << "Expected parsed preferences after 3";
    }

    EXPECT_GT(parsed_preferences_after_3->docks[0].fractions[1], dock_preferences{}.fractions[1]);
    EXPECT_EQ(documents.active_id(), second);
    EXPECT_FALSE(documents.active().dirty());
}
} // namespace atlas::editor::tests
