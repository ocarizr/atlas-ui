/** @file @brief Real palette XML, stable catalog identity and project selection survive reopening.
 */
#include "../../../streaming/temporary_assets.hpp"
#include "asset_files.hpp"
#include "document_file.hpp"
#include "editor_theme.hpp"
#include "editor_view.hpp"
#include <algorithm>
#include <gtest/gtest.h>

namespace atlas::editor::tests
{
/// @brief One authorized content origin, independent worker pool and isolated cleanup.
class native_project_palette_test : public testing::Test
{
  protected:
    streaming::tests::temporary_assets files; ///< Removes only this fixture's private origin.
    jobs::job_system workers{2};              ///< Drained before fixture storage is released.
    std::filesystem::path root = files.path().parent_path() / "project"; ///< Project-owned config.
};

/// @brief Editing saves a new source under the same ID; selections use IDs across restarts.
TEST_F(native_project_palette_test, SavesEditsReopensAndRestoresTheSelectedProjectPalette)
{
    auto repository = open_asset_repository(root, workers, {});
    std::shared_ptr<const ui::palette> selected;
    auto services = make_project_palette_services(*repository, root, workers, {},
                                                  [&](auto value, const auto& persist)
                                                  {
                                                      if (!persist())
                                                      {
                                                          return false;
                                                      }

                                                      selected = std::move(value);
                                                      return true;
                                                  });
    palette_authoring editor{services};
    editor.create();
    auto value = editor.definition();
    value.contract = "game.palette";
    value.colors.push_back({"primary", {1, 0, 0, 1}});
    ASSERT_TRUE(editor.replace(value));
    editor.save("custom");
    const auto ref = editor.reference();
    if (!ref)
    {
        FAIL() << "Saved palette must have a persistent identity";
        return;
    }

    EXPECT_FALSE(selected);
    EXPECT_FALSE(document_exists(root / "editor-preview.yaml"));
    editor.use();
    if (!selected)
    {
        FAIL() << "Expected selected";
    }

    EXPECT_EQ(selected->definition().contract, "game.palette");
    const auto first = repository->snapshot().document().records.front().source;
    value.colors.back().value = {0, 1, 0, 1};
    ASSERT_TRUE(editor.replace(value));
    editor.save("custom");
    EXPECT_EQ(editor.reference(), ref);
    EXPECT_TRUE(document_exists(root / first.root / first.path));
    EXPECT_NE(repository->snapshot().document().records.front().source, first);
    editor.use();
    auto reopened = open_asset_repository(root, workers, {});
    const auto restored = restore_project_palette(*reopened, root, workers, {});
    EXPECT_EQ(restored->definition().contract, "game.palette");
    EXPECT_EQ(*restored->try_color(*restored->try_find("primary")), (ui::rgba{0, 1, 0, 1}));
    EXPECT_EQ(reopened->snapshot().document().records.front().reference, *ref);
}

/// @brief Rejected activation cannot write project configuration or mutate chrome colors.
TEST_F(native_project_palette_test, FailedActivationDoesNotPersistSelection)
{
    auto repository = open_asset_repository(root, workers, {});
    const editor_theme chrome;
    const auto colors = chrome.context()->snapshot();
    auto services = make_project_palette_services(*repository, root, workers, {},
                                                  [](const auto&, const auto&)
                                                  {
                                                      return false;
                                                  });
    palette_authoring editor{std::move(services)};
    editor.create();
    editor.save("custom");
    EXPECT_FALSE(editor.use());
    EXPECT_FALSE(document_exists(root / "editor-preview.yaml"));
    EXPECT_EQ(chrome.context()->snapshot(), colors);
    write_editor_source(root / "editor-preview.yaml", "version: 1\nversion: 1\n");
    EXPECT_EQ(restore_project_palette(*repository, root, workers, {})->definition().contract,
              "atlas.project.v1");
}

/// @brief Real accessible owner commands connect the inspector to durable storage and live
/// previews.
TEST_F(native_project_palette_test,
       EditorInspectorCreatesSavesAndUsesProjectPaletteWithoutChangingChrome)
{
    auto repository = open_asset_repository(root, workers, {});
    const auto mount = mount_editor_assets(repository->snapshot(), root, workers, {});
    const auto colors = std::make_shared<ui::palette_context>(default_project_palette());
    document_session session{new_document(), {.storage = *mount, .palette = colors}};
    editor_view view{session, workers, "unused.xml", {}};
    view.bind_assets(*repository, root);
    const auto channel = std::make_shared<accessibility::channel>();
    view.bind_accessibility(channel);
    const window::window_state state{1280, 900, 1};
    (void)view.snapshot(state, {});
    const auto chrome = view.theme().context()->snapshot();
    const auto identity = session.preview().snapshot().session();
    const auto history = session.revision_id();
    const auto invoke = [&](std::string_view label)
    {
        const auto snapshot = channel->read();
        const auto found = std::ranges::find_if(snapshot->nodes(),
                                                [&](const auto& node)
                                                {
                                                    return node.name.starts_with(label);
                                                });
        if (found == snapshot->nodes().end())
        {
            FAIL() << "Missing palette inspector command: " << label;
        }

        EXPECT_TRUE(channel->request({found->id, accessibility::action::invoke}));
        (void)view.snapshot(state, {});
    };
    invoke("Project palettes...");
    invoke("Create palette");
    invoke("Save palette");
    ASSERT_EQ(repository->snapshot().document().records.size(), 1);
    EXPECT_FALSE(document_exists(root / "editor-preview.yaml"));
    invoke("Use saved palette in previews");
    EXPECT_TRUE(document_exists(root / "editor-preview.yaml"));
    EXPECT_EQ(view.theme().context()->snapshot(), chrome);
    EXPECT_EQ(session.palette_context(), colors);
    EXPECT_EQ(session.preview().snapshot().session(), identity);
    EXPECT_EQ(session.revision_id(), history);
}
} // namespace atlas::editor::tests
