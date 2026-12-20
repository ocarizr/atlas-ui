/** @file @brief Workspace ribbon input, document ownership and dock walkthroughs. */
#include "../../../streaming/temporary_assets.hpp"
#include "animation_panel.hpp"
#include "asset_files.hpp"
#include "libs/platform/windows/editor/asset_acquisition.hpp"
#include "workspace_shell_test.hpp"
#include <atlas/mvvm_content/document.hpp>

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
    EXPECT_THROW((void)node("clip_1"), std::runtime_error);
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
    EXPECT_THROW((void)node("Events"), std::runtime_error);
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
    EXPECT_THROW((void)node("root / width"), std::runtime_error);
    EXPECT_FALSE(session.dirty());
}

/// @brief Verify saved values and Ribbon focus across a complete modal round trip.
TEST_F(workspace_shell_test, ProjectSettingsReloadsSavedValuesAndRestoresRibbonFocus)
{
    project_package_settings saved;
    saved.launch.name = "Atlas Sample";
    saved.launch.version = "0.1";
    project_actions actions;
    actions.settings.load = [&]
    {
        return project_settings_data{saved, {{{}, "Current Flow Manager graph"}}};
    };
    actions.settings.save = [&](const auto& value)
    {
        saved = value;
    };
    view->bind_project_actions(std::move(actions));
    frame();
    invoke("Project");
    invoke("Project Settings");
    EXPECT_TRUE(node("Project name").focused);
    key(input::key::tab);
    EXPECT_TRUE(node("Version").focused);
    key(input::key::end);
    key(input::key::backspace);
    const std::array text{input::event{.kind = input::event_kind::text_input, .control = U'2'}};
    frame(text);
    key(input::key::enter);
    EXPECT_EQ(saved.launch.version, "0.2");
    key(input::key::escape);
    EXPECT_TRUE(node("Project Settings").focused);
    invoke("Project Settings");
    EXPECT_EQ(node("Version").description, "0.2");
}

/// @brief Keep the footer available while scrolling a short themed form.
TEST_F(workspace_shell_test, ProjectSettingsKeepsActionsVisibleOnShortThemedViewports)
{
    project_actions actions;
    actions.settings.load = []
    {
        return project_settings_data{};
    };
    actions.settings.save = [](const auto&)
    {
    };
    actions.settings.encryption = []
    {
    };
    view->bind_project_actions(std::move(actions));
    frame();
    invoke("Project");
    invoke("Project Settings");
    view->theme().configure({"light", {}});
    state.height = 370;
    frame();
    EXPECT_TRUE(node("Close").enabled);
    EXPECT_THROW((void)node("Bundle Encryption..."), std::runtime_error);
    for (unsigned row = 0; row < 7 && node("Down").enabled; ++row)
    {
        invoke("Down");
    }

    EXPECT_TRUE(node("Bundle Encryption...").enabled);
    EXPECT_TRUE(node("Close").enabled);
}

/// @brief Launch packaging from the Ribbon while keeping the settings modal for configuration.
TEST_F(workspace_shell_test, ProjectRibbonPackagesOutsideSettingsAndReportsCompletion)
{
    std::promise<std::filesystem::path> completed;
    project_actions actions;
    actions.settings.load = []
    {
        return project_settings_data{};
    };
    actions.package = [&](bool incremental)
    {
        EXPECT_FALSE(incremental);
        return completed.get_future();
    };
    actions.cook = [](bool)
    {
        return std::future<std::filesystem::path>{};
    };
    view->bind_project_actions(std::move(actions));
    frame();
    invoke("Project");
    invoke("Project Settings");
    EXPECT_THROW((void)node("Package Project"), std::runtime_error);
    invoke("Close");
    invoke("Incremental Cook");
    invoke("Package Project");
    EXPECT_FALSE(node("Package Project").enabled);
    completed.set_value("Example");
    frame();
    EXPECT_TRUE(node("Package Project").focused);
    EXPECT_TRUE(node("Package Project").enabled);
    EXPECT_EQ(node("Package created in Example").kind, accessibility::role::text);
}

/// @brief The Ribbon toggle selects the real cook mode and an active job owns the command.
TEST_F(workspace_shell_test, ProjectRibbonSelectsIncrementalOrFullCook)
{
    std::promise<std::filesystem::path> incremental;
    std::promise<std::filesystem::path> full;
    std::vector<bool> modes;
    project_actions actions;
    actions.cook = [&](bool reuse)
    {
        modes.push_back(reuse);
        return reuse ? incremental.get_future() : full.get_future();
    };
    view->bind_project_actions(std::move(actions));
    frame();
    invoke("Project");
    EXPECT_TRUE(node("Incremental Cook").checked);
    invoke("Cook Project");
    EXPECT_FALSE(node("Cook Project").enabled);
    EXPECT_FALSE(node("Incremental Cook").enabled);
    incremental.set_value("cache_one");
    frame();
    EXPECT_TRUE(node("Cook Project").focused);
    EXPECT_EQ(node("Cooked content in cache_one").kind, accessibility::role::text);
    invoke("Incremental Cook");
    EXPECT_FALSE(node("Incremental Cook").checked);
    invoke("Cook Project");
    full.set_exception(std::make_exception_ptr(std::runtime_error("Cook failed")));
    frame();
    EXPECT_TRUE(node("Cook Project").enabled);
    EXPECT_EQ(node("Cook failed").kind, accessibility::role::text);
    EXPECT_EQ(modes, (std::vector<bool>{true, false}));
}

/// @brief Project operations remain distinct from the open document controls.
TEST_F(workspace_shell_test, ProjectTabSeparatesProjectCommandsFromFileActions)
{
    EXPECT_TRUE(node("File").enabled);
    EXPECT_TRUE(node("New Document").enabled);
    EXPECT_THROW((void)node("New Project"), std::runtime_error);
    invoke("Project");
    EXPECT_TRUE(node("Project").selected);
    EXPECT_THROW((void)node("New Document"), std::runtime_error);
    EXPECT_FALSE(node("New Project").enabled);
    EXPECT_FALSE(node("Open Project").enabled);
    EXPECT_FALSE(node("Save Project").enabled);
    EXPECT_FALSE(node("Project Settings").enabled);
    std::vector<std::string> calls;
    view->bind_project_actions({[&](const auto&)
                                {
                                    calls.emplace_back("new");
                                },
                                [&]
                                {
                                    calls.emplace_back("open");
                                },
                                [&]
                                {
                                    calls.emplace_back("save");
                                },
                                {.load =
                                     [&]
                                 {
                                     calls.emplace_back("settings");
                                     return project_settings_data{};
                                 },
                                 .save = {},
                                 .encryption = {}}});
    frame();
    invoke("New Project");
    EXPECT_FALSE(node("Create Project").enabled);
    EXPECT_TRUE(node("Project name").focused);
    key(input::key::escape);
    invoke("Open Project");
    invoke("Save Project");
    invoke("Project Settings");
    EXPECT_EQ(calls, (std::vector<std::string>{"open", "save", "settings"}));
}

/// @brief A pointer activation spans two rendered frames, including after a creation failure.
TEST_F(workspace_shell_test, ProjectPromptValidatesAndRetriesPointerSubmission)
{
    std::filesystem::path destination;
    unsigned attempts = 0;
    view->bind_project_actions({[&](const auto& folder)
                                {
                                    destination = folder;
                                    if (++attempts == 1)
                                    {
                                        throw std::runtime_error("Creation failed");
                                    }
                                },
                                {},
                                {}});
    frame();
    invoke("Project");
    invoke("New Project");
    streaming::tests::temporary_assets directory;
    const auto parent = directory.path().parent_path();
    auto clipboard = parent.string();
    view->bind_clipboard({[&]
                          {
                              return std::optional{clipboard};
                          },
                          {}});
    const auto paste = [&](std::string_view label)
    {
        invoke(label);
        input::event modifier{.device = {1, input::device_kind::keyboard},
                              .control = static_cast<unsigned>(input::key::control),
                              .value = {1, 0}};
        frame(std::span{&modifier, 1});
        key(input::key::a);
        key(input::key::v);
        modifier.value = {};
        frame(std::span{&modifier, 1});
    };
    paste("Location");
    clipboard = "CON.xml";
    paste("Project name");
    EXPECT_FALSE(node("Create Project").enabled);
    clipboard = "Atlas prompt test project";
    paste("Project name");
    ASSERT_TRUE(node("Create Project").enabled);
    const auto click_create = [&]
    {
        const auto bounds = node("Create Project").bounds;
        input::event pointer{.device = {2, input::device_kind::pointer},
                             .control = input::pointer_control::primary,
                             .value = {1, 0},
                             .position = {static_cast<float>(bounds.x + bounds.width / 2),
                                          static_cast<float>(bounds.y + bounds.height / 2)}};
        frame(std::span{&pointer, 1});
        pointer.value = {};
        frame(std::span{&pointer, 1});
    };
    click_create();
    ASSERT_EQ(attempts, 1U);
    EXPECT_EQ(node("Creation failed").name, "Creation failed");
    click_create();
    EXPECT_EQ(attempts, 2U);
    EXPECT_EQ(destination, parent / clipboard);
    EXPECT_TRUE(node("New Project").focused);
}

/// @brief Rejected drops expose the candidate and policy while the source is still held.
TEST_F(workspace_shell_test, DesignerExplainsRejectedDropBeforeRelease)
{
    const auto center = [&](std::string_view label) -> input::input_value
    {
        const auto bounds = node(label).bounds;
        return {static_cast<float>(bounds.x + bounds.width / 2),
                static_cast<float>(bounds.y + bounds.height / 2)};
    };
    const auto destination = center("element_0 [Visual]");
    const input::event press{.device = {2, input::device_kind::pointer},
                             .control = input::pointer_control::primary,
                             .value = {1, 0},
                             .position = center("Add Visual")};
    frame(std::span{&press, 1});
    const input::event move{.kind = input::event_kind::pointer_motion,
                            .device = press.device,
                            .value = destination,
                            .position = destination};
    const auto staged = view->snapshot(state, std::span{&move, 1});
    ASSERT_TRUE(staged->drag);
    EXPECT_EQ(staged->drag.value_or(ui::drag_feedback{}).operation, ui::drag_operation::none);
    EXPECT_EQ(staged->drag_message, "Inside element_0 | A visual leaf cannot contain children");
    EXPECT_FALSE(staged->quads.empty());
    EXPECT_FALSE(documents.active().can_undo());
}

/// @brief Route caret movement and clipboard shortcuts to the active Designer field.
TEST_F(workspace_shell_test, DesignerReplacesSelectedTextThroughClipboard)
{
    std::string clipboard = "2";
    view->bind_clipboard({[&]
                          {
                              return std::optional{clipboard};
                          },
                          [&](std::string_view value)
                          {
                              clipboard = value;
                              return true;
                          }});
    invoke("Add Visual");
    invoke("Width (dp): 120");
    const input::event control{.device = {1, input::device_kind::keyboard},
                               .control = static_cast<unsigned>(input::key::control),
                               .value = {1, 0}};
    auto release = control;
    release.value = {};
    key(input::key::end);
    key(input::key::left);
    auto shift = control;
    shift.control = static_cast<unsigned>(input::key::shift);
    frame(std::span{&shift, 1});
    key(input::key::left);
    shift.value = {};
    frame(std::span{&shift, 1});
    frame(std::span{&control, 1});
    key(input::key::x);
    EXPECT_EQ(clipboard, "2");
    clipboard = "8";
    key(input::key::v);
    frame(std::span{&release, 1});
    key(input::key::enter);
    EXPECT_EQ(documents.active().document().elements.back().requested.width, 180.F);
}

/// @brief Exercise typed insertion, direct dimensions and failed draft cleanup through chrome.
TEST_F(workspace_shell_test, DesignerAddsTypedElementsAndCommitsNumericDrafts)
{
    invoke("Add Canvas");
    ASSERT_EQ(documents.active().document().elements.size(), 3U);
    EXPECT_TRUE(std::holds_alternative<ui::canvas_layout>(
        documents.active().document().elements.back().panel));
    invoke("Add Visual");
    ASSERT_EQ(documents.active().document().elements.size(), 4U);
    invoke("Width (dp): 120");
    const std::array text{input::event{.kind = input::event_kind::text_input, .control = '8'},
                          input::event{.kind = input::event_kind::text_input, .control = '0'}};
    frame(text);
    key(input::key::enter);
    EXPECT_EQ(documents.active().document().elements.back().requested.width, 80.F);
    const auto revision = documents.active().revision_id();
    const auto* preview = &documents.active().preview();
    invoke("Width (dp): 80");
    const std::array invalid{input::event{.kind = input::event_kind::text_input, .control = '-'},
                             input::event{.kind = input::event_kind::text_input, .control = '1'}};
    frame(invalid);
    key(input::key::enter);
    EXPECT_EQ(documents.active().revision_id(), revision);
    EXPECT_EQ(&documents.active().preview(), preview);
    EXPECT_TRUE(documents.active().undo());
    EXPECT_EQ(documents.active().document().elements.back().requested.width, 120.F);
}

/// @brief Apply a mixed width edit to several elements as one revision.
TEST_F(workspace_shell_test, DesignerEditsMixedWidthsInOneUndo)
{
    invoke("Add Visual");
    invoke("Multi-select");
    invoke("root [Vertical]");
    invoke("Width (dp): Mixed");
    const std::array text{input::event{.kind = input::event_kind::text_input, .control = '9'}};
    frame(text);
    key(input::key::enter);
    const auto& elements = documents.active().document().elements;
    EXPECT_EQ(elements.front().requested.width, 9.F);
    EXPECT_EQ(elements.back().requested.width, 9.F);
    ASSERT_TRUE(documents.active().undo());
    EXPECT_FALSE(documents.active().document().elements.front().requested.width_fixed);
    EXPECT_EQ(documents.active().document().elements.back().requested.width, 120.F);
}

/// @brief Synchronize a painted hit with the hierarchy and contextual slot fields.
TEST_F(workspace_shell_test, DesignerPicksPaintedElementAndOffersItsCanvasSlot)
{
    invoke("Add Canvas");
    invoke("Add Visual");
    auto& session = documents.active();
    const auto id = std::string{session.selected()};
    const auto frame = view->snapshot(state, {});
    const auto quad =
        std::ranges::find(frame->quads, session.preview_element(id), &ui::paint_quad::target);
    ASSERT_NE(quad, frame->quads.end());
    const input::input_value point{quad->bounds.x + quad->bounds.width / 2,
                                   quad->bounds.y + quad->bounds.height / 2};
    invoke("root [Vertical]");
    const std::array click{input::event{.device = {2, input::device_kind::pointer},
                                        .control = input::pointer_control::primary,
                                        .value = {1, 0},
                                        .position = point},
                           input::event{.device = {2, input::device_kind::pointer},
                                        .control = input::pointer_control::primary,
                                        .position = point}};
    this->frame(click);
    EXPECT_EQ(session.selected(), id);
    invoke("Parent slot");
    EXPECT_TRUE(node("X anchor min (0–1): 0").enabled);
    invoke("Visual transform");
    EXPECT_TRUE(node("Translation X (dp): 0").enabled);
}

/// @brief The Overlay migration and removal commands have separate hit areas.
TEST_F(workspace_shell_test, DesignerSeparatesOverlayMigrationFromRemoval)
{
    invoke("Add Overlay");
    invoke("Identity");
    const auto remove = node("Remove subtree").bounds;
    const auto migrate = node("Migrate Overlay layers").bounds;
    EXPECT_LE(remove.y + remove.height, migrate.y);
}

/// @brief Grid slot edits validate track bounds before changing the preview or undo history.
TEST_F(workspace_shell_test, DesignerGridInspectorValidatesAndCommitsCellEdits)
{
    invoke("Add Grid");
    invoke("Add Visual");
    invoke("Parent slot");
    auto& session = documents.active();
    const auto revision = session.revision_id();
    const auto* preview = &session.preview();
    const auto before = ui_content::write_xml(session.document());

    edit_field("Column (0-based): auto", U"1");
    EXPECT_EQ(session.revision_id(), revision);
    EXPECT_EQ(&session.preview(), preview);
    EXPECT_EQ(ui_content::write_xml(session.document()), before);
    EXPECT_TRUE(node("Column (0-based): auto").enabled);

    edit_field("Row (0-based): auto", U"2");
    const auto slot = session.document().elements.back().grid.value_or(ui::grid_slot{});
    EXPECT_EQ(slot.position, (ui::grid_cell{2, 0}));
    EXPECT_TRUE(node("Row (0-based): 2").enabled);
    ASSERT_TRUE(session.undo());
    EXPECT_EQ(ui_content::write_xml(session.document()), before);
    ASSERT_TRUE(session.redo());
    EXPECT_EQ(session.document().elements.back().grid, slot);
}

/// @brief Exercise the Inspector with both supported stack axes.
class designer_stack_test : public workspace_shell_test, public testing::WithParamInterface<bool>
{
};

/// @brief The stack order field moves a child on its main axis and is undoable.
TEST_P(designer_stack_test, DesignerStackInspectorEditsOrderAndUpdatesPreview)
{
    const bool horizontal = GetParam();
    invoke(horizontal ? "Add Horizontal" : "Add Vertical");
    const auto parent = std::string{documents.active().selected()};
    invoke("Add Visual");
    const auto first_child = std::string{documents.active().selected()};
    invoke(parent + (horizontal ? " [Horizontal]" : " [Vertical]"));
    invoke("Add Visual");
    const auto second_child = std::string{documents.active().selected()};

    invoke(first_child + " [Visual]");
    invoke("Parent slot");
    EXPECT_TRUE(node("Grow (weight): 1").enabled);
    EXPECT_TRUE(node("Shrink (weight): 1").enabled);

    const auto main_position = [&](std::string_view id)
    {
        const auto packet = view->snapshot(state, {});
        const auto target = documents.active().preview_element(id);
        const auto quad = std::ranges::find(packet->quads, target, &ui::paint_quad::target);
        if (quad == packet->quads.end())
        {
            throw std::runtime_error("Stack child is missing from the preview paint packet");
        }

        return horizontal ? quad->bounds.x : quad->bounds.y;
    };
    EXPECT_LT(main_position(first_child), main_position(second_child));
    const auto before = ui_content::write_xml(documents.active().document());
    edit_field("Order: 0", U"2");
    EXPECT_GT(main_position(first_child), main_position(second_child));
    EXPECT_TRUE(node("Order: 2").enabled);
    ASSERT_TRUE(documents.active().undo());
    EXPECT_EQ(ui_content::write_xml(documents.active().document()), before);
}

INSTANTIATE_TEST_SUITE_P(StackAxes, designer_stack_test, testing::Bool(),
                         [](const testing::TestParamInfo<bool>& info)
                         {
                             return info.param ? "Horizontal" : "Vertical";
                         });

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
    const auto model = write(
        "hud.xml", assets::asset_type::view_model,
        mvvm_content::write_xml({"hud", {{"label", std::string{"Initial"}}}, {}, {{"changed"}}}));
    const auto script = write("hud.lua", assets::asset_type::script,
                              "---@atlas-handler on_changed\n"
                              "error('Do not run this source while editing')\n"
                              "return {on_changed = function() end}\n");
    auto& widget = documents.active();
    ASSERT_TRUE(
        widget.attach_model({"hud", model}, mount_editor_assets(*repository, root, jobs, {})));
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
    legacy_preferences.replace(legacy_preferences.find("version: 4"), 10, "version: 3");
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
