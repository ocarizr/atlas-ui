/** @file @brief Designer gestures, layout and Inspector history. */
#include "workspace_shell_test.hpp"

namespace atlas::editor::tests
{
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
            ADD_FAILURE() << "Missing preview paint for " << id;
            return 0.0F;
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
} // namespace atlas::editor::tests
