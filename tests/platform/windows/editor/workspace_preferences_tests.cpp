/** @file @brief Workspace bookmarks and named layout walkthroughs. */
#include "workspace_shell_test.hpp"
#include <type_traits>

namespace atlas::editor::tests
{
static_assert(std::is_nothrow_move_constructible_v<workspace_preferences>);
static_assert(std::is_nothrow_move_assignable_v<workspace_preferences>);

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
                                     return true;
                                 },
                                 [](const auto&)
                                 {
                                     return true;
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

    const auto parsed = parse_workspace_preferences(preferences);
    if (!parsed)
    {
        FAIL() << "Expected parsed";
    }

    auto missing = *parsed;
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
    ASSERT_TRUE(documents.active().edit_element("element_0",
                                                [](auto& element)
                                                {
                                                    element.caption = "Saved label";
                                                }));
    frame();
    invoke("Save second.xml");
    invoke("first.xml *");
    invoke("Save first.xml");
    invoke("Workspace");
    invoke("Accessibility");
    invoke("second.xml");
    invoke("element_0 | Text | Saved label");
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
                                     return true;
                                 },
                                 [](const auto&)
                                 {
                                     return true;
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

/// @brief Use the in-editor picker and retain presets when restoring defaults.
TEST_F(workspace_shell_test, SavesAndLoadsNamedLayoutsFromTheRibbon)
{
    invoke("first.xml *");
    const auto revision = documents.active().revision_id();
    const auto* preview = &documents.active().preview();
    invoke("View");
    invoke("Load Layout");
    EXPECT_EQ(node("No saved layouts").name, "No saved layouts");
    invoke("Load Layout");
    invoke("Hide Inspector");
    name_layout(U" Review ");
    invoke("Restore default layout");
    const auto restored = parse_workspace_preferences(preferences);
    if (!restored)
    {
        FAIL() << "Expected restored";
    }

    const auto& prefs = *restored;
    EXPECT_TRUE(prefs.layouts(0).at("Review").collapsed(workspace_dock::inspector));
    EXPECT_EQ(parse_workspace_preferences(write_workspace_preferences(prefs)), prefs);
    view->enable_workspace_shell(preferences,
                                 [&](std::string_view bytes)
                                 {
                                     preferences = bytes;
                                     return true;
                                 });
    state = {1920, 1350, 1.5F};
    frame();
    invoke("Load Layout");
    EXPECT_TRUE(node("Review").focused);
    key(input::key::enter);
    EXPECT_TRUE(node("Show Inspector").enabled);
    EXPECT_EQ(documents.active_id(), first);
    EXPECT_TRUE(documents.active().dirty());
    EXPECT_TRUE(documents.active().can_undo());
    EXPECT_EQ(documents.active().selected(), selected);
    EXPECT_EQ(documents.active().revision_id(), revision);
    EXPECT_EQ(&documents.active().preview(), preview);
}

/// @brief A workspace owns its names and replacing one requires a separate confirmation.
TEST_F(workspace_shell_test, ConfirmsReplacementAndKeepsPresetsLocalToTheirWorkspace)
{
    invoke("View");
    invoke("Hide Inspector");
    name_layout(U"Review");
    invoke("Restore default layout");
    name_layout(U"Review");
    const auto before = preferences;
    EXPECT_TRUE(node("Cancel").focused);
    key(input::key::escape);
    EXPECT_EQ(preferences, before);

    name_layout(U"Review");
    reject_preferences = true;
    invoke("Replace Layout");
    EXPECT_EQ(preferences, before);
    EXPECT_TRUE(node("Replace Layout").enabled);
    reject_preferences = false;
    invoke("Replace Layout");
    const auto after_replacement = parse_workspace_preferences(preferences);
    if (!after_replacement)
    {
        FAIL() << "Workspace preferences must remain readable after layout replacement";
    }

    EXPECT_FALSE(after_replacement->layouts(0).at("Review").collapsed(workspace_dock::inspector));

    invoke("Workspace");
    invoke("Accessibility");
    invoke("View");
    invoke("Load Layout");
    EXPECT_EQ(node("No saved layouts").name, "No saved layouts");
    key(input::key::escape);
    invoke("Hide Inspector");
    name_layout(U"Review");
    name_layout(U"Overview");
    invoke("Load Layout");
    EXPECT_TRUE(node("Overview").focused);
    EXPECT_TRUE(node("Review").enabled);
    const auto restored = parse_workspace_preferences(preferences);
    if (!restored)
    {
        FAIL() << "Expected restored";
    }

    const auto& prefs = *restored;
    EXPECT_EQ(prefs.layouts(0).size(), 1U);
    EXPECT_EQ(prefs.layouts(4).size(), 2U);
    EXPECT_TRUE(prefs.layouts(4).at("Review").collapsed(workspace_dock::inspector));
    EXPECT_FALSE(prefs.layouts(0).at("Review").collapsed(workspace_dock::inspector));
}

/// @brief Every named layout is reachable even when the dropdown needs multiple pages.
TEST_F(workspace_shell_test, ListsAllLayoutsAtCompactViewportSize)
{
    workspace_preferences prefs;
    prefs.ribbon = 3;
    for (std::size_t index = 0; index < 9; ++index)
    {
        prefs.layouts(0).emplace("Layout " + std::to_string(index), dock_preferences{});
    }

    prefs.layouts(0).at("Layout 8").toggle(workspace_dock::inspector);
    view->enable_workspace_shell(write_workspace_preferences(prefs));
    state = {800, 640, 1};
    frame();
    invoke("Load Layout");
    EXPECT_TRUE(node("Layout 0").focused);
    for (std::size_t page = 0; page < prefs.layouts(0).size() && node("More layouts").enabled;
         ++page)
    {
        invoke("More layouts");
    }

    invoke("Layout 8");
    EXPECT_TRUE(node("Show Inspector").enabled);
}

/// @brief The Project tab survives a restart independently of the retired Layout tab ID.
TEST(workspace_shell, PersistsProjectManagementTab)
{
    workspace_preferences preferences;
    preferences.ribbon = 4;
    const auto parsed_preferences =
        parse_workspace_preferences(write_workspace_preferences(preferences));
    if (!parsed_preferences)
    {
        FAIL() << "Expected parsed preferences";
    }

    EXPECT_EQ(parsed_preferences->ribbon, 4U);
}

/// @brief Existing preference files remain valid without bookmarks or named layouts.
TEST(workspace_shell, ReadsVersionOneDocksAndMigratesTheOldViewTab)
{
    constexpr std::string_view legacy = R"(version: 1
workspace: designer
ribbon: 4
ribbon_collapsed: false
docks:
  designer: [0.22, 0.25, 0.28, 0.5, 0.5, 2]
  flow: [0.22, 0.24, 0.28, 0.5, 0.5, 0]
  viewmodels: [0.22, 0.24, 0.28, 0.5, 0.5, 0]
  localization: [0.22, 0.24, 0.28, 0.5, 0.5, 0]
  accessibility: [0.22, 0.24, 0.28, 0.5, 0.5, 0]
)";
    const auto restored = parse_workspace_preferences(legacy);
    if (!restored)
    {
        FAIL() << "Expected restored";
    }

    const auto& result = *restored;
    EXPECT_EQ(result.ribbon, 3U);
    EXPECT_FLOAT_EQ(result.docks[0].fractions[1], 0.25F);
    EXPECT_TRUE(result.docks[0].collapsed(workspace_dock::inspector));
    EXPECT_TRUE(result.bookmarks[0].source.empty());
    EXPECT_TRUE(result.layouts(0).empty());
}
} // namespace atlas::editor::tests
