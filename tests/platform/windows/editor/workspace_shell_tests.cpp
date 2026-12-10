/** @file @brief Workspace ribbon input, document ownership, and dock persistence walkthroughs. */
#include "editor_view.hpp"
#include "workspace_shell.hpp"
#include <algorithm>
#include <gtest/gtest.h>

namespace atlas::editor::tests
{
namespace
{
/// @brief Exercise the real Atlas chrome with isolated storage and immutable semantic snapshots.
class workspace_shell_test : public testing::Test
{
  protected:
    /// @brief Start with an unsaved first document and a distinct clean active document.
    void SetUp() override
    {
        first = documents.open("first.xml");
        ASSERT_TRUE(documents.active().apply(edit_kind::add_child));
        selected = documents.active().selected();
        second = documents.open("second.xml");
        view = std::make_unique<editor_view>(documents, jobs, diagnostics::services{});
        view->enable_workspace_shell({},
                                     [&](std::string_view bytes)
                                     {
                                         if (reject_preferences)
                                         {
                                             throw std::runtime_error("fixture write failure");
                                         }

                                         preferences = bytes;
                                     });
        view->bind_accessibility(channel);
        frame();
    }

    /// @brief Draw and publish the same semantic frame as the native window.
    void frame(std::span<const input::event> events = {})
    {
        view->accessibility_coordinates({.scale = state.dpi_scale});
        (void)view->snapshot(state, events);
    }

    /// @brief Copy the current named element before retiring its owning snapshot.
    accessibility::node node(std::string_view label)
    {
        const auto snapshot = channel->read();
        const auto found = std::ranges::find(snapshot->nodes(), label, &accessibility::node::name);
        if (found == snapshot->nodes().end())
        {
            throw std::runtime_error("Missing workspace control: " + std::string{label});
        }

        return *found;
    }

    /// @brief Perform the command a native accessibility client would request.
    void invoke(std::string_view label)
    {
        const auto target = node(label);
        ASSERT_TRUE(channel->request({target.id, target.select ? accessibility::action::select
                                                               : accessibility::action::invoke}));
        frame();
    }

    /// @brief Deliver ordered physical key press and release to Atlas input.
    void key(input::key code)
    {
        const std::array events{input::event{.device = {1, input::device_kind::keyboard},
                                             .control = static_cast<unsigned>(code),
                                             .value = {1, 0}},
                                input::event{.device = {1, input::device_kind::keyboard},
                                             .control = static_cast<unsigned>(code)}};
        frame(events);
    }

    jobs::job_system jobs{2}; ///< Outlives all composition owners.
    /// @brief Typed preview mount with no external assets.
    streaming::catalog_streamer storage{
        jobs,
        assets::catalog::compile({assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23")}),
        {}};
    std::map<std::filesystem::path, ui_content::document> sources; ///< Saved fixture sources.
    /// @brief In-memory UI source storage.
    document_workspace documents{
        {storage},
        {[this](const auto& path) -> std::optional<ui_content::document>
         {
             if (const auto found = sources.find(path); found != sources.end())
             {
                 return found->second;
             }

             return path.filename().string().ends_with(".atlas-recovery.xml")
                        ? std::nullopt
                        : std::optional{new_document()};
         },
         [this](const auto& path, const auto& source)
         {
             sources.insert_or_assign(path, source);
         },
         [this](const auto& path)
         {
             sources.erase(path);
         }}};
    /// @brief Session-local assistive request ingress and snapshot.
    std::shared_ptr<accessibility::channel> channel = std::make_shared<accessibility::channel>();
    std::string preferences;                        ///< Last atomically written preference bytes.
    bool reject_preferences = false;                ///< Inject a storage write failure.
    std::uint64_t first = 0;                        ///< Dirty UI document identity.
    std::uint64_t second = 0;                       ///< Initially active UI document identity.
    std::string selected;                           ///< Original selection in the dirty document.
    window::window_state state{1280, 900, 1};       ///< Physical extent and DPI scale.
    std::string saved_graph;                        ///< Last serialized graph source.
    std::unique_ptr<editor_flow::persistence> flow; ///< Optional separate graph owner.
    std::unique_ptr<editor_view> view;              ///< Retired before either document owner.
};
} // namespace

/// @brief Restart with different tab IDs and a different initially active document.
TEST_F(workspace_shell_test, RestoresSelectedDocumentAndElementAfterRestart)
{
    invoke("first.xml *");
    invoke("Save first.xml");
    ASSERT_TRUE(view->preserve());
    ASSERT_FALSE(preferences.empty());

    document_workspace reopened{{storage},
                                {[&](const auto& path) -> std::optional<ui_content::document>
                                 {
                                     const auto found = sources.find(path);
                                     return found == sources.end() ? std::nullopt
                                                                   : std::optional{found->second};
                                 },
                                 [](const auto&, const auto&)
                                 {
                                 },
                                 [](const auto&)
                                 {
                                 }}};
    const auto fallback = reopened.open("second.xml");
    const auto target = reopened.open("first.xml");
    reopened.activate(fallback);
    editor_view restarted{reopened, jobs, {}};
    restarted.enable_workspace_shell(preferences);
    EXPECT_EQ(reopened.active_id(), target);
    EXPECT_EQ(reopened.active().selected(), selected);
    EXPECT_FALSE(reopened.active().dirty());
    EXPECT_FALSE(reopened.active().can_undo());

    auto missing = parse_workspace_preferences(preferences);
    missing.bookmarks[0].element = "removed_element";
    reopened.active().select("root");
    restarted.enable_workspace_shell(write_workspace_preferences(missing));
    EXPECT_EQ(reopened.active_id(), target);
    EXPECT_EQ(reopened.active().selected(), "root");
    EXPECT_FALSE(reopened.active().can_undo());

    reopened.activate(fallback);
    reopened.close(target, close_policy::discard);
    restarted.enable_workspace_shell(write_workspace_preferences(missing));
    EXPECT_EQ(reopened.active_id(), fallback);
    EXPECT_EQ(reopened.active().selected(), "root");
}

/// @brief Each authoring workspace can return to its own most recent tab and element.
TEST_F(workspace_shell_test, RestoresIndependentBookmarkForEachAuthoringWorkspace)
{
    invoke("first.xml *");
    invoke("Save first.xml");
    invoke("Workspace");
    invoke("Accessibility");
    invoke("second.xml");
    invoke("element_0 [Visual]");
    ASSERT_TRUE(view->preserve());

    document_workspace reopened{{storage},
                                {[&](const auto& path) -> std::optional<ui_content::document>
                                 {
                                     const auto found = sources.find(path);
                                     return found == sources.end() ? std::nullopt
                                                                   : std::optional{found->second};
                                 },
                                 [](const auto&, const auto&)
                                 {
                                 },
                                 [](const auto&)
                                 {
                                 }}};
    const auto accessible = reopened.open("second.xml");
    const auto designer = reopened.open("first.xml");
    view = std::make_unique<editor_view>(reopened, jobs, diagnostics::services{});
    view->enable_workspace_shell(preferences);
    view->bind_accessibility(channel);
    frame();
    EXPECT_EQ(reopened.active_id(), accessible);
    EXPECT_EQ(reopened.active().selected(), "element_0");
    invoke("UI Designer");
    EXPECT_EQ(reopened.active_id(), designer);
    EXPECT_EQ(reopened.active().selected(), selected);
    EXPECT_FALSE(reopened.active().dirty());
    EXPECT_FALSE(reopened.active().can_undo());
    view.reset();
}

/// @brief Retain dirty documents when choosing another workspace or a specific document tab.
TEST_F(workspace_shell_test, WorkspaceRibbonPreservesIndependentDrafts)
{
    invoke("Workspace");
    invoke("ViewModels");
    EXPECT_EQ(documents.active_id(), second);
    invoke("UI Designer");
    invoke("first.xml *");
    EXPECT_EQ(documents.active_id(), first);
    EXPECT_TRUE(documents.active().dirty());
    EXPECT_EQ(documents.active().selected(), selected);
    invoke("Undo first.xml");
    EXPECT_FALSE(documents.active().dirty());
    invoke("second.xml");
    EXPECT_EQ(documents.active_id(), second);
    EXPECT_FALSE(documents.active().can_undo());
}

/// @brief A workspace round trip restores a logical focus target after the chrome is rebuilt.
TEST_F(workspace_shell_test, RestoresWorkspaceFocusAcrossAWorkspaceRoundTrip)
{
    invoke("Workspace");
    const auto root = node("root [Vertical]");
    ASSERT_TRUE(channel->request({root.id, accessibility::action::focus}));
    frame();
    EXPECT_TRUE(node("root [Vertical]").focused);
    invoke("root [Vertical]");
    invoke("Accessibility");
    EXPECT_TRUE(node("Accessibility").selected);
    invoke("element_0 [Visual]");
    EXPECT_EQ(documents.active().selected(), "element_0");
    invoke("UI Designer");
    EXPECT_TRUE(node("root [Vertical]").focused);
    EXPECT_EQ(documents.active().selected(), "root");
    invoke("Accessibility");
    EXPECT_EQ(documents.active().selected(), "element_0");
    EXPECT_EQ(documents.active_id(), second);
}

/// @brief Ribbon history follows a bound Flow owner and leaves the UI draft alone.
TEST_F(workspace_shell_test, SavesTheExplicitFlowOwner)
{
    editor_flow::document initial;
    initial.id = "test_flow";
    initial.graph.regions = {{"viewport", "", ""}};
    flow = std::make_unique<editor_flow::persistence>(
        "graph.xml", initial,
        editor_flow::storage{[](const auto&)
                             {
                                 return std::optional<std::string>{};
                             },
                             [&](const auto&, std::string_view xml)
                             {
                                 saved_graph = xml;
                             },
                             [](const auto&)
                             {
                             }});
    view->bind_flow(*flow);
    frame();
    invoke("first.xml *");
    invoke("Workspace");
    invoke("Flow");
    const auto graph_controls = channel->read();
    const auto graph_nodes = graph_controls->nodes();
    for (const auto* label : {"Save Flow", "Undo", "Redo", "Edit", "View", "Layout"})
    {
        EXPECT_EQ(std::ranges::find(graph_nodes, label, &accessibility::node::name),
                  graph_nodes.end())
            << label;
    }

    EXPECT_NE(std::ranges::find(graph_nodes, "Connect", &accessibility::node::name),
              graph_nodes.end());
    EXPECT_EQ(std::ranges::count(graph_nodes, "Save test_flow", &accessibility::node::name), 1);
    invoke("Save test_flow");
    EXPECT_FALSE(saved_graph.empty());
    EXPECT_FALSE(flow->edit().dirty());
    EXPECT_TRUE(documents.active().dirty());

    auto previous_preferences = preferences;
    const auto ribbon = previous_preferences.find("ribbon: 2");
    ASSERT_NE(ribbon, std::string::npos);
    previous_preferences.replace(ribbon, std::string_view{"ribbon: 2"}.size(), "ribbon: 4");
    view->enable_workspace_shell(previous_preferences);
    frame();
    EXPECT_TRUE(node("Workspace").selected);
    invoke("first.xml *");
    EXPECT_TRUE(node("UI Designer").selected);
    EXPECT_TRUE(node("View").enabled);
    const auto designer_controls = channel->read();
    const auto designer_nodes = designer_controls->nodes();
    EXPECT_EQ(std::ranges::find(designer_nodes, "Layout", &accessibility::node::name),
              designer_nodes.end());
    EXPECT_EQ(documents.active_id(), first);
}

/// @brief Keyboard traversal and activation work without a pointer or assistive invoke.
TEST_F(workspace_shell_test, TraversesRibbonWithKeyboardAndSkipsUnavailableCommands)
{
    EXPECT_FALSE(node("Play").enabled);
    EXPECT_FALSE(channel->request({node("Play").id, accessibility::action::invoke}));
    EXPECT_FALSE(node("Undo second.xml").enabled);
    key(input::key::tab);
    EXPECT_TRUE(node("Save second.xml").focused);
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
    const auto width = node("- Width").bounds;
    const auto visibility = node("Visible").bounds;
    const auto generation = node("Item generation...").bounds;
    EXPECT_LE(width.y + width.height, generation.y);
    EXPECT_LE(visibility.y + visibility.height, generation.y);

    invoke("Item generation...");
    EXPECT_TRUE(node("Item generation | Back").enabled);
    const auto details = channel->read();
    EXPECT_EQ(std::ranges::find(details->nodes(), "- Width", &accessibility::node::name),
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
    EXPECT_GT(parse_workspace_preferences(preferences).docks[0].fractions[1],
              dock_preferences{}.fractions[1]);
    invoke("Restore default layout");

    const auto before = preferences;
    reject_preferences = true;
    invoke("Hide Inspector");
    EXPECT_EQ(node("Inspector").bounds, initial);
    EXPECT_EQ(preferences, before);
    reject_preferences = false;
    invoke("Hide Inspector");
    const auto hidden = parse_workspace_preferences(preferences);
    EXPECT_TRUE(hidden.docks[0].collapsed(workspace_dock::inspector));
    EXPECT_FALSE(hidden.docks[4].collapsed(workspace_dock::inspector));
    EXPECT_EQ(node("Show Inspector").name, "Show Inspector");
    auto legacy_preferences = preferences;
    const auto ribbon = legacy_preferences.find("ribbon: 3");
    ASSERT_NE(ribbon, std::string::npos);
    legacy_preferences.replace(ribbon, std::string_view{"ribbon: 3"}.size(), "ribbon: 4");
    view->enable_workspace_shell(legacy_preferences,
                                 [&](std::string_view bytes)
                                 {
                                     preferences = bytes;
                                 });
    state = {1920, 1350, 1.5F};
    frame();
    EXPECT_TRUE(node("View").selected);
    EXPECT_TRUE(node("Show Inspector").enabled);
    invoke("Restore default layout");
    EXPECT_EQ(parse_workspace_preferences(preferences).docks[0], dock_preferences{});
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
    EXPECT_GT(parse_workspace_preferences(preferences).docks[0].fractions[1],
              dock_preferences{}.fractions[1]);
    EXPECT_EQ(documents.active_id(), second);
    EXPECT_FALSE(documents.active().dirty());
}

/// @brief Geometry follows the design reference and stays within compact logical extents.
TEST(workspace_shell, DefaultDesignerRegionsAndInvalidPreferences)
{
    const ui::layout_rect area{8, 124, 1264, 746};
    const auto plan = arrange_workspace(area, {});
    EXPECT_LT(plan.library.y, plan.hierarchy.y);
    EXPECT_LT(plan.hierarchy.x, plan.preview.x);
    EXPECT_LT(plan.preview.x, plan.inspector.x);
    EXPECT_LT(plan.preview.y + plan.preview.height, plan.content.y);
    EXPECT_EQ(plan.content.x, area.x);
    EXPECT_EQ(plan.content.width, plan.animations.width);
    EXPECT_FLOAT_EQ(plan.animations.x + plan.animations.width, area.x + area.width);
    const auto compact = arrange_workspace({8, 168, 304, 180}, {});
    EXPECT_GT(compact.preview.width, 0.F);
    EXPECT_EQ(compact.hierarchy.width, 0.F);
    EXPECT_EQ(compact.content.height, 0.F);
    EXPECT_THROW((void)parse_workspace_preferences("version: 2"), std::invalid_argument);
}
} // namespace atlas::editor::tests
