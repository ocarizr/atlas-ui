/** @file @brief Native authoring workflow through Atlas input, preview and streamer persistence. */
#include "../../../streaming/temporary_assets.hpp"
#include "document_file.hpp"
#include "editor_view.hpp"
#include <gtest/gtest.h>
#include <limits>

namespace atlas::editor::tests
{
namespace
{
/// @brief Send physical pointer samples through the same Atlas routes as the editor window.
void click(editor_view& view, const window::window_state& state, input::input_value position)
{
    const std::array events{input::event{.device = {1, input::device_kind::pointer},
                                         .control = input::pointer_control::primary,
                                         .value = {1, 0},
                                         .position = position},
                            input::event{.device = {1, input::device_kind::pointer},
                                         .control = input::pointer_control::primary,
                                         .position = position}};
    (void)view.snapshot(state, events);
}
} // namespace

/// @brief Click real controls, persist an authored edit and replace the preview by reopening it.
TEST(editor_authoring, EditsAndReopensThroughAtlasControls)
{
    streaming::tests::temporary_assets files;
    jobs::job_system jobs{2};
    const auto catalog =
        assets::catalog::compile({assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23")});
    streaming::catalog_streamer storage{jobs, catalog, {}};
    document_session session{new_document(), {storage}};
    editor_view view{session, jobs, files.path(), {}};
    const window::window_state state{960, 540, 1};
    const auto initial = view.snapshot(state, {});
    EXPECT_FALSE(initial->atlas->pages().empty());
    click(view, state, {750, 225});
    ASSERT_EQ(session.document().elements.size(), 3U);
    EXPECT_EQ(session.selected(), "element_1");
    click(view, state, {750, 190});
    ASSERT_FALSE(session.document().elements.back().requested.visible);
    click(view, state, {96, 18});
    ASSERT_FALSE(session.dirty());
    const auto saved = ui_content::write_xml(session.document());
    const auto published = open_document(files.path(), jobs, {});
    if (!published)
    {
        FAIL() << "Cannot read the published widget";
    }

    EXPECT_EQ(ui_content::write_xml(*published), saved);
    click(view, state, {245, 18});
    EXPECT_TRUE(session.document().elements.back().requested.visible);
    click(view, state, {162, 18});
    EXPECT_EQ(ui_content::write_xml(session.document()), saved);
    EXPECT_FALSE(session.dirty());
    EXPECT_FALSE(session.can_undo());
    EXPECT_EQ(session.preview().size(), 3U);
}

/// @brief A failed serialization leaves the previously published document available.
TEST(editor_authoring, FailedSavePreservesPreviousXml)
{
    streaming::tests::temporary_assets files;
    jobs::job_system jobs{1};
    const auto source = new_document();
    save_document(files.path(), source, {});
    auto invalid = source;
    invalid.elements.back().parent = "missing";
    EXPECT_FALSE(save_document(files.path(), invalid, {}));
    const auto published = open_document(files.path(), jobs, {});
    if (!published)
    {
        FAIL() << "Cannot read the published widget";
    }

    EXPECT_EQ(ui_content::write_xml(*published), ui_content::write_xml(source));
}

/// @brief A native replacement failure removes its temporary file.
TEST(editor_authoring, FailedReplacementRetiresTemporaryFile)
{
    streaming::tests::temporary_assets files;
    const auto destination = files.path();
    ASSERT_TRUE(std::filesystem::create_directory(destination));
    EXPECT_FALSE(save_document(destination, new_document(), {}));
    for (const auto& item : std::filesystem::directory_iterator(destination.parent_path()))
    {
        EXPECT_EQ(item.path(), destination);
    }
}

/// @brief Verify a larger authored preview survives a rejected reopen after resize and sparse edit.
TEST(editor_authoring, ResizedDensePreviewSurvivesRejectedReopen)
{
    streaming::tests::temporary_assets files;
    jobs::job_system jobs{2};
    const auto catalog =
        assets::catalog::compile({assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23")});
    streaming::catalog_streamer storage{jobs, catalog, {}};
    auto source = new_document();
    const auto parent = source.elements.front().id;
    for (std::size_t row = 0; row < 128; ++row)
    {
        auto& node = source.elements.emplace_back();
        node.id = "row_" + std::to_string(row);
        node.parent = parent;
        node.caption = node.id;
        node.requested = {.width = 64, .height = 24, .width_fixed = true, .height_fixed = true};
        node.paint.fill = true;
    }

    document_session session{std::move(source), {storage}};
    editor_view view{session, jobs, files.path(), {}};
    const window::window_state compact{960, 540, 1};
    const window::window_state wide{1440, 900, 1};
    ASSERT_TRUE(view.snapshot(compact, {}));
    session.select("row_17");
    ASSERT_TRUE(session.apply(edit_kind::wider));
    ASSERT_TRUE(view.snapshot(wide, {}));
    save_document(files.path(), session.document(), {});
    const auto saved = ui_content::write_xml(session.document());
    auto opened = open_document(files.path(), jobs, {});
    if (!opened)
    {
        FAIL() << "Expected opened";
    }

    ASSERT_TRUE(session.replace(std::move(*opened), true));
    auto& published = session.preview();
    auto rejected = session.document();
    rejected.elements.back().parent = "missing";
    EXPECT_FALSE(session.replace(std::move(rejected), true));
    EXPECT_EQ(&session.preview(), &published);
    EXPECT_EQ(ui_content::write_xml(session.document()), saved);
    EXPECT_FALSE(session.dirty());
    EXPECT_TRUE(view.snapshot(compact, {}));
}

/// @brief A real multi-frame hierarchy drag publishes one revision and shares feedback geometry.
TEST(editor_authoring, HierarchyDragUsesCaptureAndOneUndoAcrossFrames)
{
    streaming::tests::temporary_assets files;
    jobs::job_system jobs{2};
    const auto catalog =
        assets::catalog::compile({assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23")});
    streaming::catalog_streamer storage{jobs, catalog, {}};
    auto source = new_document();
    ui_content::element panel;
    panel.id = "panel";
    panel.parent = "root";
    panel.panel = ui::vertical_layout{};
    source.elements.push_back(panel);
    document_session session{source, {storage}};
    session.mark_saved();
    editor_view view{session, jobs, files.path(), {}};
    const window::window_state state{960, 540, 1};
    const auto initial = view.snapshot(state, {});
    const input::event press{.device = {1, input::device_kind::pointer},
                             .control = input::pointer_control::primary,
                             .value = {1, 0},
                             .position = {40, 115}};
    (void)view.snapshot(state, std::span{&press, 1});
    const input::event motion{.kind = input::event_kind::pointer_motion,
                              .device = {1, input::device_kind::pointer},
                              .value = {40, 140},
                              .position = {40, 140}};
    const auto feedback = view.snapshot(state, std::span{&motion, 1});
    ASSERT_TRUE(feedback->drag);
    EXPECT_EQ(feedback->base, initial);
    EXPECT_TRUE(feedback->quads.empty());
    EXPECT_EQ(feedback->drag.value_or(ui::drag_feedback{}).operation, ui::drag_operation::move);
    const input::event release{.device = {1, input::device_kind::pointer},
                               .control = input::pointer_control::primary,
                               .position = {40, 140}};
    const auto committed = view.snapshot(state, std::span{&release, 1});
    EXPECT_FALSE(committed->drag);
    EXPECT_EQ(session.document().elements.back().id, "element_0");
    EXPECT_EQ(session.document().elements.back().parent, "panel");
    ASSERT_TRUE(session.undo());
    EXPECT_EQ(ui_content::write_xml(session.document()), ui_content::write_xml(source));
    EXPECT_FALSE(session.can_undo());
    EXPECT_FALSE(session.dirty());
}

/// @brief A malformed suffix rejects the entire native batch before a valid click can edit data.
TEST(editor_authoring, RejectsMalformedInputBeforeExecutingValidPrefix)
{
    streaming::tests::temporary_assets files;
    jobs::job_system jobs{2};
    const auto catalog =
        assets::catalog::compile({assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23")});
    streaming::catalog_streamer storage{jobs, catalog, {}};
    document_session session{new_document(), {storage}};
    editor_view view{session, jobs, files.path(), {}};
    const window::window_state state{960, 540, 1};
    (void)view.snapshot(state, {});
    const auto before = ui_content::write_xml(session.document());
    const std::array events{input::event{.device = {1, input::device_kind::pointer},
                                         .control = input::pointer_control::primary,
                                         .value = {1, 0},
                                         .position = {750, 225}},
                            input::event{.device = {1, input::device_kind::pointer},
                                         .control = input::pointer_control::primary,
                                         .position = {750, 225}},
                            input::event{.kind = input::event_kind::pointer_motion,
                                         .device = {1, input::device_kind::pointer},
                                         .value = {std::numeric_limits<float>::quiet_NaN(), 0}}};
    EXPECT_FALSE(view.snapshot(state, events));
    EXPECT_EQ(ui_content::write_xml(session.document()), before);
    EXPECT_FALSE(session.can_undo());
}

} // namespace atlas::editor::tests
