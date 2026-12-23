/** @file @brief Project commands and workspace defaults. */
#include "../../../streaming/temporary_assets.hpp"
#include "workspace_shell_test.hpp"

namespace atlas::editor::tests
{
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

/// @brief A refused project save stops both export paths before any work is launched.
TEST_F(workspace_shell_test, RecoveryConflictBlocksProjectSaveAndExports)
{
    ASSERT_TRUE(documents.active().apply(edit_kind::add_child));
    const auto revision = documents.active().revision_id();
    unsigned builds = 0;
    auto conflict = project_save_status::document_recovery;
    project_actions actions;
    actions.save = [&]
    {
        return conflict;
    };
    actions.cook = actions.package = [&](bool)
    {
        ++builds;
        return std::future<std::filesystem::path>{};
    };
    view->bind_project_actions(std::move(actions));
    frame();
    invoke("Project");
    invoke("Save Project");
    EXPECT_TRUE(has_node("Resolve document recovery before saving the project"));
    invoke("Cook Project");
    EXPECT_EQ(builds, 0U);
    conflict = project_save_status::flow_recovery;
    invoke("Package Project");
    EXPECT_TRUE(has_node("Resolve flow recovery before saving the project"));
    EXPECT_EQ(builds, 0U);
    EXPECT_EQ(documents.active_id(), second);
    EXPECT_EQ(documents.active().revision_id(), revision);
    EXPECT_TRUE(documents.active().dirty());
    EXPECT_TRUE(documents.active().can_undo());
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
                                    return project_save_status::saved;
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
