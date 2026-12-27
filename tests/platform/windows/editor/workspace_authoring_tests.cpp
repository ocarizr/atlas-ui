/** @file @brief Workspace tabs, model authoring and Flow command ownership. */
#include "../../../streaming/temporary_assets.hpp"
#include "asset_files.hpp"
#include "libs/platform/windows/editor/asset_acquisition.hpp"
#include "workspace_shell_test.hpp"
#include <atlas/mvvm_content/document.hpp>

namespace atlas::editor::tests
{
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

/// @brief Save and attach a typed definition through the same controls used by the editor.
TEST_F(workspace_shell_test, ViewModelsWorkspaceSavesAttachesAndKeepsWidgetSelection)
{
    streaming::tests::temporary_assets directory;
    const auto root = directory.path().parent_path();
    auto repository = open_asset_repository(root, jobs, {});
    view->bind_assets(*repository, root);
    documents.active().select("element_0");
    frame();
    invoke("Workspace");
    invoke("ViewModels");
    invoke("New ViewModel");
    invoke("Add declaration");
    edit_field("Name | field_1", U"shown");
    invoke("Save ViewModel");
    ASSERT_EQ(repository->browse(assets::asset_type::view_model).size(), 1U);
    EXPECT_FALSE(documents.active().dirty());
    invoke("Attach to current widget");
    ASSERT_EQ(documents.active().document().models.size(), 1U);
    EXPECT_EQ(documents.active().document().models.front().name, "view_model");
    EXPECT_EQ(documents.active().selected(), "element_0");
    EXPECT_EQ(documents.active().compatible_fields("view_model", ui::property::visible),
              (std::vector<std::string>{"shown"}));
    const auto revision = documents.active().revision_id();
    edit_field("Default | false", U"true");
    invoke("Save ViewModel");
    EXPECT_EQ(repository->browse(assets::asset_type::view_model).front().record.revision, 2U);
    EXPECT_EQ(documents.active().revision_id(), revision);
    edit_field("Name | shown", U"renamed");
    invoke("Save ViewModel");
    EXPECT_EQ(repository->browse(assets::asset_type::view_model).front().record.revision, 2U);
    EXPECT_TRUE(node("Save ViewModel").enabled);
    view.reset();
}

/// @brief The default window leaves room to edit the docked schema with its widget visible.
TEST_F(workspace_shell_test, ViewModelsKeepsPreviewAndDockAuthoringAtTheDefaultWindowSize)
{
    streaming::tests::temporary_assets directory;
    const auto root = directory.path().parent_path();
    auto repository = open_asset_repository(root, jobs, {});
    state.width = 960;
    state.height = 540;
    view->bind_assets(*repository, root);
    frame();
    invoke("Workspace");
    invoke("ViewModels");
    EXPECT_FALSE(node("Design Preview").offscreen);
    const auto scene = view->snapshot(state, {});
    const auto preview = documents.active().preview().snapshot().session();
    EXPECT_TRUE(std::ranges::any_of(scene->quads,
                                    [preview](const auto& quad)
                                    {
                                        return quad.target.session == preview &&
                                               quad.clip.y > 400.F && quad.clip.height > 0.F;
                                    }));
    invoke("UI Designer");
    invoke("Bind");
    invoke("Attach ViewModel");
    invoke("New ViewModel");
    invoke("Add declaration");
    EXPECT_TRUE(node("Default | false").enabled);
    EXPECT_FALSE(node("Default | false").offscreen);
    EXPECT_EQ(documents.active_id(), second);
    EXPECT_EQ(documents.active().selected(), "root");
    view.reset();
}

/// @brief Real Designer controls edit preview text and admit only declared Event handlers.
TEST_F(workspace_shell_test, DesignerTestsTextAndValidatesLuaRoutesWithoutRunningSource)
{
    streaming::tests::temporary_assets directory;
    const auto root = directory.path().parent_path();
    auto repository = open_asset_repository(root, jobs, {});
    const auto write = [&](std::string path, assets::asset_type type, std::string_view source)
    {
        auto bytes = std::make_shared<const streaming::asset_bytes>(source.begin(), source.end());
        return repository->write_authored({std::string{assets::format_type(type)}, std::move(path)},
                                          type, {bytes, {}, asset_source_hash(*bytes)});
    };
    const auto xml = mvvm_content::try_write_xml(
        {"hud", {{"label", std::string{"Initial"}}}, {}, {{"changed"}}});
    ASSERT_NE(xml.value_if(), nullptr);
    const auto model = write("hud.xml", assets::asset_type::view_model, *xml.value_if());
    const auto script = write("hud.lua", assets::asset_type::script,
                              "---@atlas-handler on_changed\n"
                              "error('Do not run this source while editing')\n"
                              "return {on_changed = function() end}\n");
    if (!model)
    {
        FAIL() << "Expected model";
    }

    ASSERT_TRUE(script);
    auto& widget = documents.active();
    ASSERT_TRUE(
        widget.attach_model({"hud", *model}, mount_editor_assets(*repository, root, jobs, {})));
    widget.select("element_0");
    ASSERT_TRUE(widget.edit_element("element_0",
                                    [](auto& node)
                                    {
                                        node.caption = "Authored";
                                    }));
    view->bind_assets(*repository, root);
    frame();

    invoke("Identity");
    invoke("Bind");
    invoke("hud");
    invoke("label");
    invoke("Bound");
    invoke("Resolved value | Initial");
    const auto revision = widget.revision_id();
    edit_field("Edit test value", U"Test caption");
    const auto caption_target = widget.preview_element("element_0");
    EXPECT_EQ(widget.preview().text(caption_target), "Test caption");
    const auto rendered = view->snapshot(state, {});
    EXPECT_TRUE(std::ranges::any_of(rendered->quads,
                                    [caption_target](const auto& quad)
                                    {
                                        return quad.target == caption_target && quad.texture != 0;
                                    }));
    EXPECT_EQ(widget.revision_id(), revision);
    invoke("Reset to schema default");
    EXPECT_EQ(widget.preview().text(widget.preview_element("element_0")), "Initial");
    invoke("Property Inspector");

    invoke("Widget settings");
    invoke("Use selected script");
    EXPECT_EQ(widget.document().script.value_or(ui_content::widget_behavior{}).script.source,
              script);
    invoke("Add Event route…");
    edit_field("Lua handler | ", U"missing");
    EXPECT_FALSE(node("Add widget Event route").enabled);
    EXPECT_TRUE(widget.document().script.value_or(ui_content::widget_behavior{}).events.empty());
    edit_field("Lua handler | missing", U"on_changed");
    ASSERT_TRUE(node("Add widget Event route").enabled);
    invoke("Add widget Event route");
    const auto behavior = widget.document().script.value_or(ui_content::widget_behavior{});
    ASSERT_EQ(behavior.events.size(), 1U);
    EXPECT_EQ(behavior.events.front().handler, "on_changed");
    view.reset();
}

/// @brief A workspace round trip restores a logical focus target after the chrome is rebuilt.
TEST_F(workspace_shell_test, RestoresWorkspaceFocusAcrossAWorkspaceRoundTrip)
{
    ASSERT_TRUE(documents.active().edit_element("element_0",
                                                [](auto& element)
                                                {
                                                    element.caption = "Focusable example";
                                                }));
    frame();
    invoke("Workspace");
    const auto root = node("root [Vertical]");
    ASSERT_TRUE(channel->request({root.id, accessibility::action::focus}));
    frame();
    EXPECT_TRUE(node("root [Vertical]").focused);
    invoke("root [Vertical]");
    invoke("Accessibility");
    EXPECT_TRUE(node("Accessibility").selected);
    invoke("element_0 | Text | Focusable example");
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
                                 return true;
                             },
                             [](const auto&)
                             {
                                 return true;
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

    EXPECT_NE(std::ranges::find(graph_nodes, "Add node", &accessibility::node::name),
              graph_nodes.end());
    EXPECT_EQ(std::ranges::find(graph_nodes, "Content Browser", &accessibility::node::name),
              graph_nodes.end());
    EXPECT_EQ(std::ranges::count(graph_nodes, "Save test_flow", &accessibility::node::name), 1);
    invoke("Save test_flow");
    EXPECT_FALSE(saved_graph.empty());
    EXPECT_FALSE(flow->edit().dirty());
    EXPECT_TRUE(documents.active().dirty());

    auto previous_preferences = preferences;
    previous_preferences.replace(previous_preferences.find("version: 4"), 10, "version: 3");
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
    EXPECT_EQ(std::ranges::find(designer_nodes, "Load Layout", &accessibility::node::name),
              designer_nodes.end());
    EXPECT_EQ(documents.active_id(), first);
}
} // namespace atlas::editor::tests
