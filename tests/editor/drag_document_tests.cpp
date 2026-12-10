/** @file @brief Editor hierarchy moves are atomic, validated and one undo step. */
#include "document_session.hpp"
#include <algorithm>
#include <gtest/gtest.h>

namespace atlas::editor::tests
{
/// @brief Isolate drag participants, callbacks and document history for each test.
class drag_document_test : public testing::Test
{
  protected:
    void SetUp() override
    {
        auto document = new_document();
        ui_content::element panel;
        panel.id = "panel";
        panel.parent = "root";
        panel.panel = ui::vertical_layout{};
        document.elements.push_back(panel);
        session.replace(std::move(document), true);
    } ///< Reproducible source and destination without external assets.

    jobs::job_system workers{1}; ///< Outlives mount and preview.
    streaming::catalog_streamer storage{
        workers,
        assets::catalog::compile({assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23")}),
        {}};                                             ///< Empty source mount.
    document_session session{new_document(), {storage}}; ///< Isolated history.
};

/// @brief Reparents in one undo and preserves stable identity.
TEST_F(drag_document_test, ReparentsInOneUndoAndPreservesStableIdentity)
{
    const auto before = ui_content::write_xml(session.document());
    ASSERT_TRUE(session.can_reparent("element_0", "panel"));
    ASSERT_TRUE(session.reparent("element_0", "panel"));
    EXPECT_EQ(session.selected(), "element_0");
    EXPECT_EQ(session.document().elements.back().id, "element_0");
    EXPECT_EQ(session.document().elements.back().parent, "panel");
    ASSERT_TRUE(session.undo());
    EXPECT_EQ(ui_content::write_xml(session.document()), before);
    EXPECT_FALSE(session.can_undo());
    EXPECT_FALSE(session.dirty());
    ASSERT_TRUE(session.redo());
    EXPECT_EQ(session.document().elements.back().parent, "panel");
}

/// @brief Rejects root leaf cycle and no op without history.
TEST_F(drag_document_test, RejectsRootLeafCycleAndNoOpWithoutHistory)
{
    const auto before = ui_content::write_xml(session.document());
    EXPECT_FALSE(session.reparent("root", "panel"));
    EXPECT_FALSE(session.reparent("panel", "element_0"));
    EXPECT_FALSE(session.reparent("element_0", "root"));
    EXPECT_FALSE(session.reparent("panel", "panel"));
    EXPECT_FALSE(session.reparent("missing", "panel"));
    EXPECT_EQ(ui_content::write_xml(session.document()), before);
    EXPECT_FALSE(session.can_undo());
    EXPECT_FALSE(session.dirty());
}

/// @brief Reject a second child before rebuilding a single-content preview.
TEST_F(drag_document_test, RejectsFullSingleContentContainerDuringPreflight)
{
    auto document = session.document();
    document.elements.back().panel = ui::size_box_layout{};
    ui_content::element content;
    content.id = "content";
    content.parent = "panel";
    document.elements.push_back(content);
    session.replace(std::move(document), true);
    const auto revision = session.revision_id();
    auto* preview = &session.preview();

    EXPECT_FALSE(session.can_reparent("element_0", "panel"));
    EXPECT_FALSE(session.reparent("element_0", "panel"));
    EXPECT_EQ(session.revision_id(), revision);
    EXPECT_EQ(&session.preview(), preview);
    EXPECT_FALSE(session.can_undo());
}

/// @brief Wrap a valid leaf root and restore it exactly through undo.
TEST_F(drag_document_test, InsertsTypedElementsAndWrapsLeafRootInOneRevision)
{
    auto source = session.document();
    source.elements.resize(1);
    source.elements.front().panel = ui::leaf_layout{};
    session.replace(source, true);
    EXPECT_FALSE(session.insert_element(element_type::canvas, "root"));
    ASSERT_TRUE(session.wrap_element("root", element_type::vertical));
    const auto wrapper = session.document().elements.front().id;
    EXPECT_TRUE(
        std::holds_alternative<ui::vertical_layout>(session.document().elements.front().panel));
    EXPECT_EQ(session.document().elements.back().parent, wrapper);
    ASSERT_TRUE(session.undo());
    EXPECT_EQ(ui_content::write_xml(session.document()), ui_content::write_xml(source));
    ASSERT_TRUE(session.redo());
    ASSERT_TRUE(session.insert_element(element_type::canvas, wrapper));
    EXPECT_TRUE(
        std::holds_alternative<ui::canvas_layout>(session.document().elements.back().panel));
}

/// @brief Give a copied subtree independent identities and permit sibling movement.
TEST_F(drag_document_test, ReordersSiblingsAndDuplicatesSubtreeWithNewStableIds)
{
    ASSERT_TRUE(session.reparent("element_0", "panel"));
    ASSERT_TRUE(session.duplicate_element("panel"));
    const auto duplicate = std::string{session.selected()};
    ASSERT_NE(duplicate, "panel");
    const auto child =
        std::ranges::find(session.document().elements, duplicate, &ui_content::element::parent);
    ASSERT_NE(child, session.document().elements.end());
    EXPECT_NE(child->id, "element_0");
    ASSERT_TRUE(session.move_element(duplicate, "panel", hierarchy_position::before));
    EXPECT_EQ(session.document().elements[1].id, duplicate);
    ASSERT_TRUE(session.undo());
    EXPECT_EQ(session.document().elements[1].id, "panel");
}

/// @brief Carry sibling placement through explicit stack ordering.
TEST_F(drag_document_test, ReorderUsesDestinationStackOrderWithoutChangingOtherKeys)
{
    auto source = session.document();
    source.elements[1].stack = ui::stack_slot{.order = 10};
    source.elements[2].stack = ui::stack_slot{.order = -4};
    session.replace(std::move(source), true);
    ASSERT_TRUE(session.move_element("element_0", "panel", hierarchy_position::before));
    EXPECT_EQ(session.document().elements[1].id, "element_0");
    EXPECT_EQ(session.document().elements[1].stack.value_or(ui::stack_slot{}).order, -4);
    EXPECT_EQ(session.document().elements[2].stack.value_or(ui::stack_slot{}).order, -4);
    ASSERT_TRUE(session.undo());
    EXPECT_EQ(session.document().elements[1].stack.value_or(ui::stack_slot{}).order, 10);
}

/// @brief Reject invalid references and full Grid placements without publishing them.
TEST_F(drag_document_test, RejectsGridOverflowAndSiblingLinkChangesWithoutPublishing)
{
    auto source = session.document();
    source.elements.front().panel = ui::canvas_layout{};
    source.elements.back().panel = ui::grid_layout{ui::grid_definition{.rows = {{}}}};
    source.elements.back().horizontal = ui_content::sibling_boundary{"element_0"};
    session.replace(std::move(source), true);
    EXPECT_FALSE(session.can_reparent("panel", "element_0"));
    EXPECT_FALSE(session.can_reparent("panel", "panel"));
    EXPECT_FALSE(session.can_reparent("element_0", "panel"));
    ASSERT_TRUE(session.insert_element(element_type::visual, "panel"));
    EXPECT_FALSE(session.insert_element(element_type::visual, "panel"));
    ASSERT_TRUE(session.undo());
    EXPECT_FALSE(session.dirty());
    EXPECT_TRUE(session.can_redo());
}

/// @brief Preserve Overlay paint order while making legacy layer normalization explicit.
TEST_F(drag_document_test, MigratesOverlayLayersInPaintOrderWithUndo)
{
    auto source = session.document();
    source.elements.front().panel = ui::overlay_layout{};
    source.elements[1].paint.layer = -10;
    source.elements[2].paint.layer = 4;
    auto third = source.elements[2];
    third.id = "last";
    source.elements.push_back(third);
    session.replace(source, true);

    ASSERT_TRUE(session.normalize_overlay_layers("root"));
    const auto& nodes = session.document().elements;
    EXPECT_EQ(nodes[1].id, "panel");
    EXPECT_EQ(nodes[2].id, "last");
    EXPECT_EQ(nodes[3].id, "element_0");
    EXPECT_EQ(nodes[3].paint.layer, 0);
    ASSERT_TRUE(session.undo());
    EXPECT_EQ(ui_content::write_xml(session.document()), ui_content::write_xml(source));
}

/// @brief Keep the stable ID and sibling references when an authored label changes.
TEST_F(drag_document_test, RenamesWithoutBreakingLocalReferences)
{
    auto source = session.document();
    source.elements.front().panel = ui::canvas_layout{};
    source.elements.back().horizontal = ui_content::sibling_boundary{"element_0"};
    session.replace(source, true);
    session.select("element_0");
    ASSERT_TRUE(session.edit_element("element_0",
                                     [](auto& node)
                                     {
                                         node.name = "Project logo";
                                     }));
    EXPECT_EQ(session.selected(), "element_0");
    EXPECT_EQ(session.document()
                  .elements.back()
                  .horizontal.value_or(ui_content::sibling_boundary{})
                  .source,
              "element_0");
    const auto saved = ui_content::write_xml(session.document());
    EXPECT_EQ(ui_content::parse_xml({saved}).elements[1].name, "Project logo");
    ASSERT_TRUE(session.undo());
    EXPECT_EQ(ui_content::write_xml(session.document()), ui_content::write_xml(source));
}
} // namespace atlas::editor::tests
