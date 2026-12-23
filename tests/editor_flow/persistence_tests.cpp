/** @file @brief Explicit checkpoint recovery and failed atomic-write preservation. */
#include "fixture.hpp"

namespace atlas::editor_flow::tests
{
/// @brief A new unsaved graph's checkpoint remains explicitly recoverable when no source exists.
TEST(flow_persistence, OpensMissingSourceWithoutConsumingItsExistingRecovery)
{
    memory_storage files;
    const std::filesystem::path path{"flow.xml"};
    auto recovered = example();
    files.files[recovery_path(path)] = write_xml(recovered);
    document fallback;
    fallback.id = "new_flow";
    fallback.graph.regions = {{"viewport", "", ""}};
    persistence owner{path, fallback, files.adapter(), {}, true};
    EXPECT_TRUE(owner.recovery_pending());
    EXPECT_FALSE(owner.pristine_creation());
    EXPECT_TRUE(owner.edit().current().graph.screens.empty());
    const auto checkpoint = files.files.at(recovery_path(path));
    EXPECT_FALSE(owner.save_if_resolved());
    EXPECT_NO_THROW(owner.checkpoint());
    EXPECT_EQ(files.files.at(recovery_path(path)), checkpoint);
    EXPECT_FALSE(files.files.contains(path));
    EXPECT_TRUE(owner.recover());
    EXPECT_FALSE(owner.pristine_creation());
    EXPECT_EQ(owner.edit().current().graph.screens.front().id, "home");
    EXPECT_FALSE(files.files.contains(path));
}

/// @brief Either the complete XML or a single authored value can exceed its byte budget.
class oversized_orphan_test : public testing::TestWithParam<bool>
{
};

/// @brief Oversized orphan bytes remain protected even when their ID cannot be read.
TEST_P(oversized_orphan_test, protects_oversized_orphan_until_explicit_discard)
{
    memory_storage disk;
    const auto checkpoint = recovery_path("settings.xml");
    auto oversized = write_xml(example());
    if (GetParam())
    {
        oversized.resize(2 * 1024 * 1024 + 1, 'x');
    }
    else
    {
        oversized.replace(oversized.find("Home"), 4, 1025, 'x');
    }

    disk.files[checkpoint] = oversized;
    persistence file{"settings.xml", example(), disk.adapter(), {}, true};
    ASSERT_TRUE(file.recovery_pending());
    EXPECT_FALSE(file.save_if_resolved());
    file.checkpoint();
    EXPECT_EQ(disk.files.at(checkpoint), oversized);
    EXPECT_FALSE(disk.files.contains("settings.xml"));
    file.discard_recovery();
    ASSERT_TRUE(file.save_if_resolved());
    EXPECT_EQ(disk.files.at("settings.xml"), write_xml(example()));
}

INSTANTIATE_TEST_SUITE_P(recovery, oversized_orphan_test, testing::Bool(),
                         [](const auto& info)
                         {
                             return info.param ? "document" : "label";
                         });

/// @brief Reopening leaves recovery untouched until the user chooses restore or discard.
TEST(flow_persistence, restores_incomplete_checkpoint_without_overwriting_saved_source)
{
    memory_storage disk;
    disk.files["settings.xml"] = write_xml(example());
    const auto saved = disk.files.at("settings.xml");
    {
        persistence file{"settings.xml", disk.adapter()};
        auto draft = file.edit().current();
        draft.graph.regions.front().initial = "unfinished";
        file.edit().apply(std::move(draft));
        file.checkpoint();
    }
    persistence reopened{"settings.xml", disk.adapter()};
    EXPECT_TRUE(reopened.recovery_pending());
    EXPECT_FALSE(reopened.edit().dirty());
    ASSERT_TRUE(reopened.recover());
    EXPECT_TRUE(reopened.edit().dirty());
    EXPECT_EQ(reopened.edit().current().graph.regions.front().initial, "unfinished");
    EXPECT_EQ(disk.files.at("settings.xml"), saved);
    disk.fail_write = true;
    const auto checkpoint = disk.files.at(recovery_path("settings.xml"));
    const auto revision = reopened.edit().revision();
    EXPECT_THROW(reopened.save(), std::runtime_error);
    EXPECT_TRUE(reopened.edit().dirty());
    EXPECT_EQ(reopened.edit().revision(), revision);
    EXPECT_EQ(disk.files.at(recovery_path("settings.xml")), checkpoint);
    EXPECT_EQ(disk.files.at("settings.xml"), saved);
    ASSERT_TRUE(reopened.edit().undo());
    EXPECT_FALSE(reopened.edit().dirty());
    EXPECT_EQ(write_xml(reopened.edit().current()), saved);
    ASSERT_TRUE(reopened.edit().redo());
    EXPECT_EQ(reopened.edit().revision(), revision);
    EXPECT_TRUE(reopened.edit().dirty());
}

/// @brief Exercise both an unresolved recovery and a hostile storage callback.
class checkpoint_conflict_test : public testing::TestWithParam<bool>
{
};

/// @brief A failed checkpoint or close must keep both the old file and the edited revision.
TEST_P(checkpoint_conflict_test, preserves_recovery_and_history_on_rejected_checkpoint)
{
    memory_storage disk;
    disk.files["settings.xml"] = write_xml(example());
    const auto saved = disk.files.at("settings.xml");
    auto draft = example();
    draft.layout.front().label = "Recovered caption";
    disk.files[recovery_path("settings.xml")] = write_xml(draft);
    const auto old = disk.files.at(recovery_path("settings.xml"));
    auto adapter = disk.adapter();
    const auto write = adapter.write;
    session* borrowed = nullptr;
    adapter.write = [&](const auto& path, std::string_view bytes)
    {
        if (borrowed)
        {
            (void)borrowed->undo();
        }

        write(path, bytes);
    };
    const bool restore = GetParam();
    persistence file{"settings.xml", adapter, restore};
    if (restore)
    {
        borrowed = &file.edit();
    }

    auto next = file.edit().current();
    next.layout.front().label = "New edit";
    file.edit().apply(std::move(next));
    const auto revision = file.edit().revision();
    if (!restore)
    {
        EXPECT_FALSE(file.save_if_resolved());
        EXPECT_TRUE(file.recovery_pending());
    }

    EXPECT_THROW(file.checkpoint(), std::logic_error);
    EXPECT_THROW(file.close(false), std::logic_error);
    borrowed = nullptr;
    EXPECT_EQ(disk.files.at("settings.xml"), saved);
    EXPECT_EQ(disk.files.at(recovery_path("settings.xml")), old);
    EXPECT_EQ(file.edit().revision(), revision);
    EXPECT_TRUE(file.edit().dirty());
    ASSERT_TRUE(file.edit().undo());
    ASSERT_TRUE(file.edit().redo());
    EXPECT_EQ(file.edit().revision(), revision);
    file.discard_recovery();
    file.checkpoint();
    EXPECT_NE(disk.files.at(recovery_path("settings.xml")), old);
    file.close(true);
    EXPECT_FALSE(disk.files.contains(recovery_path("settings.xml")));
    EXPECT_THROW((void)file.edit(), std::logic_error);
}

INSTANTIATE_TEST_SUITE_P(recovery, checkpoint_conflict_test, testing::Bool(),
                         [](const auto& info)
                         {
                             return info.param ? "reentrant_undo" : "unresolved_recovery";
                         });

/// @brief Explicit recovery bypasses malformed source; cleanup failure never marks the draft saved.
TEST(flow_persistence, handles_malformed_source_and_failed_cleanup_without_data_loss)
{
    memory_storage disk;
    disk.files["settings.xml"] = "<broken>";
    disk.files[recovery_path("settings.xml")] = write_xml(example());
    EXPECT_THROW((persistence{"settings.xml", disk.adapter()}), std::invalid_argument);
    persistence file{"settings.xml", disk.adapter(), true};
    EXPECT_TRUE(file.edit().dirty());
    disk.fail_remove = true;
    EXPECT_THROW(file.save(), std::runtime_error);
    EXPECT_TRUE(file.edit().dirty());
    EXPECT_TRUE(disk.files.contains(recovery_path("settings.xml")));
    disk.fail_remove = false;
    EXPECT_TRUE(file.save_if_resolved());
    EXPECT_FALSE(file.edit().dirty());
    EXPECT_FALSE(disk.files.contains(recovery_path("settings.xml")));
}

/// @brief Interrupted checkpoint replacement leaves the complete previous checkpoint recoverable.
TEST(flow_persistence, interrupted_checkpoint_and_malformed_recovery_preserve_live_state)
{
    memory_storage disk;
    persistence file{"settings.xml", example(), disk.adapter()};
    file.checkpoint();
    const auto previous = disk.files.at(recovery_path("settings.xml"));
    auto edit = file.edit().current();
    edit.layout.front().label = "New label";
    file.edit().apply(std::move(edit));
    const auto revision = file.edit().revision();
    disk.fail_write = true;
    EXPECT_THROW(file.checkpoint(), std::runtime_error);
    EXPECT_EQ(disk.files.at(recovery_path("settings.xml")), previous);
    disk.fail_write = false;
    disk.files[recovery_path("settings.xml")] = "<broken>";
    EXPECT_THROW((void)file.recover(), std::invalid_argument);
    EXPECT_EQ(file.edit().revision(), revision);
    EXPECT_EQ(file.edit().current().layout.front().label, "New label");
    file.discard_recovery();
    file.save();
    EXPECT_FALSE(file.edit().dirty());
}

/// @brief Storage callbacks may not reopen or close a persistence owner during its save.
TEST(flow_persistence, rejects_storage_callback_reentry)
{
    memory_storage disk;
    auto storage = disk.adapter();
    persistence* active = nullptr;
    const auto write = storage.write;
    storage.write = [&](const std::filesystem::path& path, std::string_view bytes)
    {
        EXPECT_THROW((void)active->edit(), std::logic_error);
        EXPECT_THROW(active->close(true), std::logic_error);
        write(path, bytes);
    };
    persistence file{"settings.xml", example(), storage};
    active = &file;
    file.save();
    EXPECT_FALSE(file.edit().dirty());
}
} // namespace atlas::editor_flow::tests
