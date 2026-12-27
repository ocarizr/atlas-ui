/** @file @brief Native editor checkpoint persistence and multi-document UI controls. */
#include "../../../streaming/temporary_assets.hpp"
#include "asset_files.hpp"
#include "document_file.hpp"
#include "editor_view.hpp"
#include <Windows.h>
#include <atlas/mvvm_content/document.hpp>
#include <gtest/gtest.h>

namespace atlas::editor::tests
{
/// @brief Give every test isolated paths and a worker pool that outlives the workspace.
class recovery_test : public testing::Test
{
  protected:
    /// @brief Route the real pointer release through the active Atlas chrome.
    static void click(editor_view& view, float x)
    {
        const std::array events{input::event{.device = {1, input::device_kind::pointer},
                                             .control = input::pointer_control::primary,
                                             .value = {1, 0},
                                             .position = {x, 520}},
                                input::event{.device = {1, input::device_kind::pointer},
                                             .control = input::pointer_control::primary,
                                             .position = {x, 520}}};
        (void)view.snapshot({960, 540, 1}, events);
    }

    streaming::tests::temporary_assets files; ///< Removed after readers and writers finish.
    jobs::job_system jobs{2};                 ///< Joined worker lifetime.
    /// @brief Empty composition mount retained until all views have retired.
    streaming::catalog_streamer assets{
        jobs,
        assets::catalog::compile({assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23")}),
        {}};
};

/// @brief Autosave and close preserve dirty bytes, while reopening requires explicit recovery.
TEST_F(recovery_test, CheckpointsAndRestoresThroughNativeStorage)
{
    const auto path = files.path();
    {
        document_workspace workspace{{assets}, make_document_storage(jobs, {})};
        (void)workspace.open(path);
        ASSERT_TRUE(workspace.active().apply(edit_kind::add_child));
        editor_view view{workspace, jobs, {}};
        ASSERT_TRUE(view.snapshot({960, 540, 1}, {}));
        view.autosave(std::chrono::steady_clock::now() + std::chrono::seconds{31});
        EXPECT_TRUE(document_exists(recovery_path(path)));
        EXPECT_FALSE(document_exists(path));
        EXPECT_TRUE(workspace.active().dirty());
        ASSERT_TRUE(workspace.active().apply(edit_kind::wider));
        EXPECT_TRUE(view.preserve());
    }

    document_workspace reopened{{assets}, make_document_storage(jobs, {})};
    (void)reopened.open_recovery(path);
    EXPECT_EQ(reopened.active().document().elements.size(), 3U);
    EXPECT_EQ(reopened.active().document().elements.back().requested.width, 136);
    reopened.save();
    EXPECT_FALSE(document_exists(recovery_path(path)));
    const auto published = open_document(path, jobs, {});
    if (!published)
    {
        FAIL() << "Missing or unreadable widget source";
    }

    EXPECT_EQ(ui_content::write_xml(*published),
              ui_content::write_xml(reopened.active().document()));
}

/// @brief A blocked native replace preserves both the prior source and a bound, recoverable draft.
TEST_F(recovery_test, LockedWidgetRecoversModelAndReopensCleanly)
{
    const auto root = files.path().parent_path();
    const auto path = root / "widget.xml";
    ASSERT_TRUE(save_document(path, new_document(), {}));
    const auto original = read_editor_source(path, jobs, {});
    ASSERT_FALSE(original.empty());
    std::string draft;
    std::uint64_t first_owner{};
    {
        auto repository = open_asset_repository(root, jobs, {});
        ASSERT_NE(repository, nullptr);
        const auto xml = mvvm_content::try_write_xml({"hud", {{"shown", false}}});
        ASSERT_NE(xml.value_if(), nullptr);
        const auto model = save_view_model_asset(*repository, "hud.xml", *xml.value_if(), {});
        if (!model)
        {
            FAIL() << "Could not publish the ViewModel";
        }

        auto mount = mount_editor_assets(*repository, root, jobs, {});
        ASSERT_NE(mount, nullptr);
        document_workspace workspace{{*mount}, make_document_storage(jobs, {})};
        ASSERT_NE(workspace.open(path), 0U);
        auto& widget = workspace.active();
        first_owner = widget.identity();
        ASSERT_TRUE(widget.attach_model({"hud", *model}, mount));
        ASSERT_TRUE(widget.select("element_0"));
        ASSERT_TRUE(widget.set_property_binding(ui::property::visible, "hud", "shown"));
        draft = ui_content::write_xml(widget.document());
        ASSERT_NE(draft, original);
        const auto revision = widget.revision_id();
        const auto handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        ASSERT_NE(handle, INVALID_HANDLE_VALUE);
        const auto release = [](void* value)
        {
            (void)CloseHandle(value);
        };
        const std::unique_ptr<void, decltype(release)> lock{handle, release};
        EXPECT_FALSE(workspace.save());
        EXPECT_EQ(read_editor_source(path, jobs, {}), original);
        EXPECT_EQ(widget.revision_id(), revision);
        EXPECT_TRUE(widget.dirty());
        EXPECT_TRUE(widget.can_undo());
        EXPECT_EQ(widget.selected(), "element_0");
        ASSERT_TRUE(workspace.checkpoint_all());
    }

    auto repository = open_asset_repository(root, jobs, {});
    ASSERT_NE(repository, nullptr);
    auto mount = mount_editor_assets(*repository, root, jobs, {});
    ASSERT_NE(mount, nullptr);
    document_workspace restored{{*mount}, make_document_storage(jobs, {})};
    ASSERT_NE(restored.open_recovery(path), 0U);
    auto& widget = restored.active();
    EXPECT_NE(widget.identity(), first_owner);
    EXPECT_EQ(read_editor_source(path, jobs, {}), original);
    EXPECT_TRUE(widget.dirty());
    EXPECT_EQ(ui_content::write_xml(widget.document()), draft);
    ASSERT_TRUE(restored.save());
    EXPECT_FALSE(document_exists(recovery_path(path)));
    ASSERT_TRUE(restored.reopen());
    EXPECT_EQ(ui_content::write_xml(widget.document()), draft);
    EXPECT_FALSE(widget.dirty());
    EXPECT_FALSE(widget.can_undo());
    EXPECT_FALSE(widget.can_redo());
    EXPECT_EQ(widget.selected(), widget.document().elements.front().id);
    EXPECT_TRUE(widget.document().elements.back().requested.visible);
    EXPECT_FALSE(widget.preview().requested(widget.preview_element("element_0")).visible);
}

/// @brief Native aliases select one owner; UI switching and closing retain independent state.
TEST_F(recovery_test, ToolbarSwitchesAndClosesTheActiveOwner)
{
    document_workspace workspace{{assets}, make_document_storage(jobs, {})};
    const auto first = workspace.open(files.path());
    auto second_path = files.path();
    second_path += ".second.xml";
    const auto second = workspace.open(second_path);
    EXPECT_EQ(workspace.open(second_path.parent_path() / "." / second_path.filename()), second);
    ASSERT_TRUE(workspace.active().apply(edit_kind::add_child));
    editor_view view{workspace, jobs, {}};
    const auto retained = view.snapshot({960, 540, 1}, {});
    if (!retained)
    {
        FAIL() << "Expected retained";
    }

    const auto quad_count = retained->quads.size();
    click(view, 30);
    EXPECT_EQ(workspace.active_id(), first);
    EXPECT_FALSE(workspace.active().can_undo());
    click(view, 30);
    EXPECT_EQ(workspace.active_id(), second);
    click(view, 140);
    EXPECT_EQ(workspace.active_id(), first);
    EXPECT_TRUE(document_exists(recovery_path(second_path)));
    EXPECT_EQ(retained->quads.size(), quad_count);
    EXPECT_FALSE(retained->quads.empty());
}

/// @brief A failed atomic replacement keeps the old recovery file and active edits intact.
TEST_F(recovery_test, FailedCheckpointRetainsLiveDocumentAndPreviousCheckpoint)
{
    const auto path = files.path();
    document_workspace workspace{{assets}, make_document_storage(jobs, {})};
    (void)workspace.open(path);
    workspace.checkpoint_all();
    const auto checkpoint = recovery_path(path);
    const auto saved_draft = open_document(checkpoint, jobs, {});
    if (!saved_draft)
    {
        FAIL() << "Missing or unreadable widget source";
    }

    const auto previous = ui_content::write_xml(*saved_draft);
    ASSERT_TRUE(workspace.active().apply(edit_kind::add_child));
    auto storage = make_document_storage(jobs, {});
    storage.write = [](const auto&, const auto&)
    {
        return false;
    };
    document_workspace failing{{assets}, std::move(storage)};
    (void)failing.open_recovery(path);
    ASSERT_TRUE(failing.active().apply(edit_kind::add_child));
    editor_view view{failing, jobs, {}};
    EXPECT_FALSE(view.preserve());
    EXPECT_EQ(failing.size(), 1U);
    EXPECT_TRUE(failing.active().can_undo());
    const auto retained_draft = open_document(checkpoint, jobs, {});
    if (!retained_draft)
    {
        FAIL() << "Missing or unreadable widget source";
    }

    EXPECT_EQ(ui_content::write_xml(*retained_draft), previous);
}
} // namespace atlas::editor::tests
