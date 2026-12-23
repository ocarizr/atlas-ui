/** @file @brief Rejected Designer gestures and drafts preserve the published document and history.
 */
#include "designer_authoring.hpp"
#include <algorithm>
#include <atlas/input/key.hpp>
#include <gtest/gtest.h>

namespace atlas::editor::tests
{
/// @brief Drive authoring through the same typed actions and draft input as the shell.
class designer_authoring_test : public testing::Test
{
  protected:
    void SetUp() override
    {
        session.mark_saved();
        designer.observe(session);
    } ///< Start with an unchanged document and no history.

    /// @brief Replace the current field contents and commit the draft with Enter.
    void enter(std::string_view text)
    {
        std::vector<input::event> events;
        for (const auto value : text)
        {
            events.push_back(
                {.kind = input::event_kind::text_input, .control = static_cast<unsigned>(value)});
        }

        events.push_back({.device = {1, input::device_kind::keyboard},
                          .control = static_cast<unsigned>(input::key::enter),
                          .value = {1, 0}});
        std::vector<input::event> forwarded;
        EXPECT_TRUE(designer.input(events, forwarded, session, {}, 1.F, status));
        EXPECT_TRUE(forwarded.empty());
    }

    jobs::job_system workers{1}; ///< Outlives the catalog and preview.
    streaming::catalog_streamer storage{
        workers,
        assets::catalog::compile({assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23")}),
        {}};                                             ///< No external assets needed.
    document_session session{new_document(), {storage}}; ///< Per-test document history.
    designer_authoring designer;                         ///< Local selection and field draft.
    std::string status;                                  ///< User-visible rejection.
};

/// @brief Release an insertion on a leaf after a valid drop and undo only the valid drop.
TEST_F(designer_authoring_test, RejectedDropPreservesPreviousUndo)
{
    const auto initial = ui_content::write_xml(session.document());
    panel_plan plan;
    designer.append_library(plan, {0, 0, 240, 300}, session, {});
    const auto visual = std::ranges::find(plan.controls, "Add Visual", &control::label);
    ASSERT_NE(visual, plan.controls.end());
    const auto& source = visual->source;
    if (!source.has_value())
    {
        ADD_FAILURE() << "The visual control has no drag source";
        return;
    }

    const ui::drop_request request{.source = {},
                                   .target = {},
                                   .payload = source->payload,
                                   .operation = ui::drag_operation::copy};
    ASSERT_TRUE(designer.drop({control_kind::select, "root"}, request, session, status));
    const auto revision = session.revision_id();
    const auto selected = std::string{session.selected()};
    const auto* preview = &session.preview();

    EXPECT_FALSE(designer.drop({control_kind::select, selected}, request, session, status));
    EXPECT_EQ(status, "A visual leaf cannot contain children");
    EXPECT_EQ(session.selected(), selected);
    EXPECT_EQ(session.revision_id(), revision);
    EXPECT_EQ(&session.preview(), preview);
    EXPECT_TRUE(session.dirty());
    ASSERT_TRUE(session.undo());
    EXPECT_EQ(ui_content::write_xml(session.document()), initial);
    EXPECT_FALSE(session.can_undo());
    EXPECT_FALSE(session.dirty());
}

/// @brief Reject incomplete and nonfinite numbers before applying any shared width edit.
TEST_F(designer_authoring_test, InvalidMixedWidthsLeaveNoHistory)
{
    const auto initial = ui_content::write_xml(session.document());
    const auto revision = session.revision_id();
    const auto* preview = &session.preview();
    ASSERT_TRUE(designer.execute({control_kind::designer, "multi"}, session, status));
    ASSERT_TRUE(designer.execute({control_kind::select, "element_0"}, session, status));
    panel_plan plan;
    designer.append_inspector(plan, {0, 0, 280, 400}, session, {});
    const auto width = std::ranges::find(plan.controls, "Width (dp): Mixed", &control::label);
    ASSERT_NE(width, plan.controls.end());

    ASSERT_TRUE(designer.execute(width->action, session, status));
    enter("12x");
    EXPECT_EQ(status, "Enter a number in the displayed unit");
    ASSERT_TRUE(designer.execute(width->action, session, status));
    enter("inf");
    EXPECT_EQ(status, "Enter a finite number");
    EXPECT_EQ(session.revision_id(), revision);
    EXPECT_EQ(&session.preview(), preview);
    EXPECT_EQ(ui_content::write_xml(session.document()), initial);
    EXPECT_FALSE(session.can_undo());
    EXPECT_FALSE(session.dirty());
}
} // namespace atlas::editor::tests
