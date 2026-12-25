/** @file @brief Accessible editor controls use the real owner routes and persisted semantics. */
#include "panel_scene.hpp"
#include "workspace_shell_test.hpp"
#include <algorithm>
#include <gtest/gtest.h>

namespace atlas::editor::tests
{
/// @brief Reject an incomplete physical batch before opening an editor input frame.
TEST(editor_input, bridge_overflow_preserves_the_next_dispatch)
{
    application::ui_input_batch batch{nullptr};
    const std::vector<input::event> oversized(4097,
                                              input::event{.kind = input::event_kind::focus_lost});
    EXPECT_EQ(batch.collect(oversized, 1.F), input::input_status::callback_capacity);
    EXPECT_TRUE(batch.values().empty());
    const std::array motion{input::event{.kind = input::event_kind::pointer_motion,
                                         .device = {1, input::device_kind::pointer},
                                         .value = {12, 16}}};
    ASSERT_EQ(batch.collect(motion, 2.F), input::input_status::ok);
    ASSERT_EQ(batch.values().size(), 1);
    EXPECT_EQ(batch.values()[0].position.x, 6.F);
    EXPECT_EQ(batch.values()[0].position.y, 8.F);
}

/// @brief Native editor controls expose meaningful names and semantic activation.
TEST(editor_accessibility, ChromeExposesNamedSemanticControls)
{
    jobs::job_system workers{1};
    ui::layout_engine layout{workers.dispatcher()};
    ui::paint_engine paint{workers.dispatcher()};
    ui::element_tree preview;
    (void)preview.create();
    panel_plan plan;
    plan.preview = {0, 40, 200, 100};
    plan.controls.push_back({{0, 0, 80, 30}, {1, 1, 1, 1}, "Save", {control_kind::save, {}}});
    panel_scene chrome{plan, preview, {0, 0, 200, 140}, 1, layout, paint, {}};
    const std::vector<input::event> oversized(4097,
                                              input::event{.kind = input::event_kind::focus_lost});
    EXPECT_FALSE(chrome.begin_input(oversized));
    ASSERT_TRUE(chrome.begin_input({}));
    const auto nodes = chrome.input().accessibility_nodes();
    ASSERT_EQ(nodes.size(), 1);
    EXPECT_EQ(nodes.front().name, "Save");
    EXPECT_TRUE(nodes.front().invoke);
    const accessibility::request request{nodes.front().id, accessibility::action::invoke};
    chrome.input().process_accessibility({&request, 1});
    const auto commands = chrome.finish_input();
    if (!commands)
    {
        FAIL() << "Expected commands";
    }

    ASSERT_EQ(commands->size(), 1);
    EXPECT_EQ(commands->front().kind, control_kind::save);
    EXPECT_FALSE(chrome.finish_input().has_value());
}

/// @brief Exercise the same window-free view API used by the native composition root.
class editor_accessibility_test : public testing::Test
{
  protected:
    jobs::job_system workers{1}; ///< Joined after UI and storage release their borrowed services.
    /// @brief Asset-free typed mount, independent from application disk content.
    streaming::catalog_streamer storage{
        workers,
        assets::catalog::compile({assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23")}),
        {}};
    document_session session{new_document(), {storage}};  ///< Per-test source and preview.
    editor_view view{session, workers, "unused.xml", {}}; ///< Uses the real snapshot/input path.
    /// @brief The native side receives only immutable values and bounded request admission.
    std::shared_ptr<accessibility::channel> channel = std::make_shared<accessibility::channel>();
    window::window_state state{960, 540,
                               1}; ///< Logical and physical extents agree in this fixture.

    void SetUp() override
    {
        view.bind_accessibility(channel);
        view.accessibility_coordinates({.x = -100, .y = 20, .scale = 2});
        (void)view.snapshot(state, {});
    } ///< Attach before the first frame exactly as the executable does.

    accessibility::node named(std::string_view name)
    {
        const auto snapshot = channel->read();
        const auto found = std::ranges::find(snapshot->nodes(), name, &accessibility::node::name);
        if (found == snapshot->nodes().end())
        {
            ADD_FAILURE() << "Missing accessible editor control: " << name;
            return {};
        }

        return *found;
    } ///< Copy values without exposing a mutable editor object to native clients.
};

/// @brief Queued activation executes even when no physical input arrived in that frame.
TEST_F(editor_accessibility_test, NativeRequestUsesNormalCommandsWithoutPointerInput)
{
    const auto target = named("Add child");
    ASSERT_TRUE(channel->request({target.id, accessibility::action::invoke}));
    (void)view.snapshot(state, {});
    EXPECT_EQ(session.document().elements.size(), 3);
    EXPECT_FALSE(channel->request({target.id, accessibility::action::invoke}));
    EXPECT_TRUE(session.undo());
    EXPECT_EQ(session.document().elements.size(), 2);
}

/// @brief Logical focus survives chrome regeneration without aliasing its retired identities.
TEST_F(editor_accessibility_test, FocusSurvivesAnEditingRebuild)
{
    auto target = named("+ Width");
    ASSERT_TRUE(channel->request({target.id, accessibility::action::focus}));
    (void)view.snapshot(state, {});
    target = named("+ Width");
    EXPECT_TRUE(target.focused);
    ASSERT_TRUE(channel->request({target.id, accessibility::action::invoke}));
    (void)view.snapshot(state, {});
    const auto rebuilt = named("+ Width");
    EXPECT_NE(target.id, rebuilt.id);
    EXPECT_TRUE(rebuilt.focused);
    const auto stable = channel->read();
    (void)view.snapshot(state, {});
    EXPECT_EQ(stable, channel->read());
}

/// @brief Follow a finding to its authored element, then leave a private focus walkthrough.
TEST_F(workspace_shell_test, AccessibilityFindingsSelectTheAuthoredElement)
{
    auto& session = documents.active();
    ASSERT_TRUE(session.apply(edit_kind::add_child));
    const auto target = std::string{session.selected()};
    ASSERT_TRUE(session.set_accessibility(
        ui::accessible_element{.role = accessibility::role::image}, false));
    session.select(session.document().elements.front().id);
    frame();
    invoke("Workspace");
    invoke("Accessibility");
    invoke("Run Checks");
    invoke(target + " | Missing accessible name");
    EXPECT_EQ(session.selected(), target);
    const auto revision = session.revision_id();
    invoke("Start Walkthrough");
    EXPECT_TRUE(node("End Walkthrough").invoke);
    key(input::key::escape);
    EXPECT_TRUE(node("Start Walkthrough").invoke);
    EXPECT_EQ(session.revision_id(), revision);
}

/// @brief Decorative parents do not hide localized descendants from the runtime semantic tree.
TEST_F(workspace_shell_test, AccessibilityTreeExposesLocalizedDescendantsAndRetiresStaleFindings)
{
    auto& session = documents.active();
    auto source = session.document();
    source.elements.front().decorative = true;
    source.elements.back().accessible = ui::accessible_element{
        .role = accessibility::role::image, .name_key = "confirm", .description_key = "missing"};
    session.replace(std::move(source), true);
    view->bind_accessibility(channel,
                             [](std::string_view key)
                             {
                                 return key == "confirm" ? std::string{"Confirm"} : std::string{};
                             });
    frame();
    invoke("Workspace");
    invoke("Accessibility");
    invoke("element_0 | Image | Confirm");
    EXPECT_EQ(session.selected(), "element_0");
    EXPECT_EQ(node("Name | Confirm | Key confirm | Host resolver").kind, accessibility::role::text);
    invoke("Run Checks");
    const auto stale = node("element_0 | Unresolved description key");
    ASSERT_TRUE(channel->request({stale.id, accessibility::action::invoke}));
    ASSERT_TRUE(session.set_accessibility(
        ui::accessible_element{.role = accessibility::role::image, .name = "Confirm"}, false));
    frame();
    EXPECT_FALSE(has_node("element_0 | Unresolved description key"));
    EXPECT_FALSE(channel->request({stale.id, accessibility::action::invoke}));
}

/// @brief Ordered keyboard and semantic gamepad actions use the same private widget focus route.
TEST_F(workspace_shell_test, AccessibilityWalkthroughReplaysFocusAndDiscardsItOnDocumentChange)
{
    auto& session = documents.active();
    auto source = session.document();
    auto& first_control = source.elements.back();
    first_control.caption = "First command";
    first_control.interaction = ui::interaction_options{.focusable = true};
    auto second_control = first_control;
    second_control.id = "second_command";
    second_control.caption = "Second command";
    source.elements.push_back(std::move(second_control));
    source.focus_input = ui_content::navigation_input{.actions = {.next = 27}};
    session.replace(std::move(source), true);
    const auto revision = session.revision_id();
    frame();
    invoke("Workspace");
    invoke("Accessibility");
    invoke("Start Walkthrough");
    key(input::key::tab);
    EXPECT_EQ(node("Focus path > element_0 | Esc ends walkthrough").kind,
              accessibility::role::text);
    invoke("Replay Next");
    EXPECT_EQ(node("Focus path > element_0 > second_command | Esc ends walkthrough").kind,
              accessibility::role::text);
    EXPECT_EQ(session.revision_id(), revision);
    EXPECT_EQ(session.selected(), "root");
    invoke("first.xml *");
    EXPECT_TRUE(node("Start Walkthrough").invoke);
    EXPECT_FALSE(has_node("Replay Next"));
}

/// @brief The default window can present semantic context and reach the editable fields.
TEST_F(workspace_shell_test, AccessibilityInspectorFitsOverviewAndFindingsAtInitialSize)
{
    ui::accessible_element expected{.role = accessibility::role::image,
                                    .description = "Account badge"};
    ASSERT_TRUE(documents.active().set_accessibility(expected, false));
    state.width = 960;
    state.height = 540;
    frame();
    invoke("Workspace");
    invoke("Accessibility");
    EXPECT_EQ(node("Description | Account badge | Literal").kind, accessibility::role::text);
    invoke("Run Checks");
    EXPECT_TRUE(node("root | Missing accessible name").focused);
    key(input::key::enter);
    const auto name = node("name:");
    const auto description = node("description: Account badge");
    EXPECT_LE(name.bounds.y + name.bounds.height, description.bounds.y);
    EXPECT_LT(description.bounds.y + description.bounds.height, node("Apply semantics").bounds.y);
    EXPECT_TRUE(name.focused);
    key(input::key::enter);
    const std::array text{input::event{.kind = input::event_kind::text_input, .control = U'A'}};
    frame(text);
    key(input::key::enter);
    EXPECT_EQ(documents.active().document().elements.front().accessible, std::optional{expected});
    key(input::key::tab);
    key(input::key::tab);
    key(input::key::tab);
    key(input::key::tab);
    if (!node("Apply semantics").focused)
    {
        key(input::key::tab);
    }

    ASSERT_TRUE(node("Apply semantics").focused);
    key(input::key::enter);
    expected.name = "A";
    EXPECT_EQ(documents.active().document().elements.front().accessible, std::optional{expected});
}

/// @brief Keep overlay text above the widget painting while showing the selected semantics.
TEST_F(workspace_shell_test, AccessibilityOverlayLabelsTheSelectionOutsideTheWidget)
{
    auto& session = documents.active();
    ASSERT_TRUE(session.edit_element(
        "element_0",
        [](auto& element)
        {
            element.accessible =
                ui::accessible_element{.role = accessibility::role::image, .name = "Account badge"};
            element.interaction = ui::interaction_options{.focusable = true};
        }));
    frame();
    invoke("Workspace");
    invoke("Accessibility");
    invoke("element_0 | Image | Account badge");
    invoke("Show overlays");
    const auto label = node("Image | Account badge | Focusable");
    const auto preview = view->snapshot(state, {});
    const auto target = session.preview_element("element_0");
    const auto painted = std::ranges::find(preview->quads, target, &ui::paint_quad::target);
    ASSERT_NE(painted, preview->quads.end());
    EXPECT_LE(label.bounds.y + label.bounds.height, painted->bounds.y);
}
} // namespace atlas::editor::tests
