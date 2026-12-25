/** @file @brief Validate editor command history and independent live preview state. */
#include "document_session.hpp"
#include "view_model_document.hpp"
#include <atlas/mvvm_content/document.hpp>
#include <gtest/gtest.h>

namespace atlas::editor::tests
{
/// @brief Isolate authoring and preview on an asset-free typed mount.
class document_test : public testing::Test
{
  protected:
    /// @brief Create a valid empty runtime catalog with a stable namespace.
    static assets::catalog catalog()
    {
        return assets::catalog::compile(
            {assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23")});
    }

    jobs::job_system jobs{1};                                 ///< Outlives streamer and preview.
    streaming::catalog_streamer storage{jobs, catalog(), {}}; ///< Asset-free source mount.
    document_session session{new_document(), {storage}};      ///< Isolated editable view.
};

/// @brief Invalid Inspector edits retain the redo path and do not replace the preview.
TEST_F(document_test, InvalidInspectorCandidatePreservesHistory)
{
    session.mark_saved();
    ASSERT_TRUE(session.apply(edit_kind::add_child));
    ASSERT_TRUE(session.undo());
    const auto revision = session.revision_id();
    const auto* preview = &session.preview();
    const auto selection = std::string{session.selected()};
    EXPECT_FALSE(session.edit_element("element_0",
                                      [](auto& element)
                                      {
                                          element.id = "renamed";
                                      }));
    EXPECT_FALSE(session.edit_element("element_0",
                                      [](auto& element)
                                      {
                                          element.horizontal =
                                              ui_content::sibling_boundary{"missing"};
                                      }));
    EXPECT_EQ(session.revision_id(), revision);
    EXPECT_EQ(session.selected(), selection);
    EXPECT_EQ(&session.preview(), preview);
    EXPECT_FALSE(session.dirty());
    EXPECT_FALSE(session.can_undo());
    EXPECT_TRUE(session.redo());
}

/// @brief An edit callback cannot overwrite a newer committed document with its stale copy.
TEST_F(document_test, InspectorRejectsStaleCandidateAfterNestedCommit)
{
    session.mark_saved();
    const auto before = ui_content::write_xml(session.document());
    EXPECT_FALSE(session.edit_element("element_0",
                                      [&](auto& element)
                                      {
                                          element.caption = "stale";
                                          EXPECT_TRUE(session.apply(edit_kind::add_child));
                                      }));
    EXPECT_EQ(session.document().elements.size(), 3U);
    EXPECT_TRUE(session.dirty());
    ASSERT_TRUE(session.undo());
    EXPECT_EQ(ui_content::write_xml(session.document()), before);
    EXPECT_FALSE(session.dirty());
    EXPECT_FALSE(session.can_undo());
}

/// @brief Exercise runtime preview pose, base restoration, history and reload.
TEST_F(document_test, TimelineScrubPreservesSourceAndUndoRestoresTheClip)
{
    using namespace std::chrono_literals;
    session.edit_animations(
        [](auto& clips)
        {
            clips.push_back({"fade",
                             "Fade",
                             {1s, {{"element_0", ui::property::opacity, {{0ms, 0}, {1s, 1}}}}}});
        });
    session.mark_saved();
    const auto xml = ui_content::write_xml(session.document());
    EXPECT_FALSE(session.seek_animation_preview("missing", 250ms));
    ASSERT_TRUE(session.seek_animation_preview("fade", 250ms));
    EXPECT_FLOAT_EQ(session.preview().requested(session.preview_element("element_0")).opacity,
                    0.25f);
    EXPECT_FALSE(session.dirty());
    EXPECT_EQ(ui_content::write_xml(session.document()), xml);

    EXPECT_TRUE(session.clear_animation_preview());
    EXPECT_FLOAT_EQ(session.preview().requested(session.preview_element("element_0")).opacity, 1.f);
    EXPECT_TRUE(session.undo());
    EXPECT_TRUE(session.document().animations.empty());
    EXPECT_TRUE(session.redo());
    EXPECT_EQ(ui_content::write_xml(session.document()), xml);
    auto parsed_session = ui_content::parse_xml({xml});
    if (!parsed_session)
    {
        FAIL() << "Expected parsed session";
    }

    ASSERT_TRUE(session.replace(*parsed_session, true));
    session.seek_animation_preview("fade", 500ms);
    EXPECT_FLOAT_EQ(session.preview().requested(session.preview_element("element_0")).opacity,
                    0.5f);
}

/// @brief Edits publish matching runtime values and history restores authored stable selection.
TEST_F(document_test, UndoRedoAndBranchMaintainSavedState)
{
    session.mark_saved();
    ASSERT_TRUE(session.apply(edit_kind::add_child));
    const auto id = std::string{session.selected()};
    ASSERT_TRUE(session.apply(edit_kind::toggle_visible));
    EXPECT_FALSE(session.document().elements.back().requested.visible);
    EXPECT_TRUE(session.dirty());
    ASSERT_TRUE(session.undo());
    EXPECT_TRUE(session.document().elements.back().requested.visible);
    ASSERT_TRUE(session.undo());
    EXPECT_FALSE(session.dirty());
    ASSERT_TRUE(session.redo());
    EXPECT_EQ(session.selected(), id);
    ASSERT_TRUE(session.apply(edit_kind::wider));
    EXPECT_FALSE(session.can_redo());
}

/// @brief Preview-only changes never mutate the document or leak into a rebuilt preview.
TEST_F(document_test, PreviewIsIndependentAndFailedReplacePreservesState)
{
    ASSERT_TRUE(session.apply(edit_kind::add_child));
    const auto before = ui_content::write_xml(session.document());
    const auto root = session.preview().snapshot().elements().front().target;
    session.preview().remove(session.preview().first_child(root));
    EXPECT_EQ(ui_content::write_xml(session.document()), before);
    auto invalid = session.document();
    invalid.elements.back().parent = "missing";
    EXPECT_FALSE(session.replace(std::move(invalid), true));
    EXPECT_EQ(ui_content::write_xml(session.document()), before);
    ASSERT_TRUE(session.undo());
    ASSERT_TRUE(session.redo());
    EXPECT_EQ(session.preview().size(), session.document().elements.size());
}

/// @brief Binding edits retain the literal and reject incompatible sources before publication.
TEST_F(document_test, PropertyBindingsKeepLiteralAndHaveIndependentUndo)
{
    const assets::asset_ref model{
        assets::parse_id("018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000001"),
        assets::asset_type::view_model};
    const auto result =
        mvvm_content::try_write_xml({"hud", {{"shown", false}, {"label", std::string{"HUD"}}}});
    ASSERT_NE(result.value_if(), nullptr);
    const auto& xml = *result.value_if();
    const auto bytes = std::make_shared<const streaming::asset_bytes>(xml.begin(), xml.end());
    streaming::storage_mount backing;
    backing.sources.emplace("hud.xml", streaming::memory_asset{bytes});
    backing.routes.push_back({model, 1, "hud.xml", 0});
    streaming::catalog_streamer mount{
        jobs,
        assets::catalog::compile(
            {model.id.space, 2, {{model, {"view_model", "hud.xml"}, 1, bytes->size()}}}),
        std::move(backing)};
    document_session bound{new_document(), {mount}};
    bound.select("element_0");
    ASSERT_TRUE(bound.attach_model({"hud", model}));
    EXPECT_EQ(bound.compatible_fields("hud", ui::property::visible),
              (std::vector<std::string>{"shown"}));
    const auto revision = bound.revision_id();
    EXPECT_FALSE(bound.set_property_binding(ui::property::visible, "hud", "label"));
    EXPECT_EQ(bound.revision_id(), revision);
    ASSERT_TRUE(bound.set_property_binding(ui::property::visible, "hud", "shown"));
    EXPECT_TRUE(bound.document().elements.back().requested.visible);
    EXPECT_FALSE(bound.preview().requested(bound.preview_element("element_0")).visible);
    ASSERT_TRUE(bound.remove_property_binding(ui::property::visible));
    EXPECT_TRUE(bound.preview().requested(bound.preview_element("element_0")).visible);
    ASSERT_TRUE(bound.undo());
    EXPECT_FALSE(bound.preview().requested(bound.preview_element("element_0")).visible);

    ASSERT_TRUE(bound.edit_element("element_0",
                                   [](auto& node)
                                   {
                                       node.caption = "Literal";
                                   }));
    EXPECT_EQ(bound.compatible_fields("hud", ui::property::text),
              (std::vector<std::string>{"label"}));
    ASSERT_TRUE(bound.set_property_binding(ui::property::text, "hud", "label"));
    bound.mark_saved();
    const auto saved = bound.revision_id();
    const auto authoring = ui_content::write_xml(bound.document());
    const auto round_trip = ui_content::parse_xml({authoring});
    if (!round_trip)
    {
        FAIL() << "Expected round trip";
    }

    EXPECT_EQ(round_trip->elements.back().properties.back().binding.target, ui::property::text);
    EXPECT_EQ(bound.preview().text(bound.preview_element("element_0")), "HUD");
    bound.set_preview_value("hud", "label", std::string{"Preview only"});
    EXPECT_EQ(bound.preview().text(bound.preview_element("element_0")), "Preview only");
    EXPECT_FALSE(bound.set_preview_value("hud", "label", true));
    EXPECT_EQ(bound.preview().text(bound.preview_element("element_0")), "Preview only");
    EXPECT_EQ(bound.revision_id(), saved);
    EXPECT_EQ(ui_content::write_xml(bound.document()), authoring);
    EXPECT_FALSE(bound.dirty());
    bound.reset_preview_value("hud", "label");
    EXPECT_EQ(bound.preview().text(bound.preview_element("element_0")), "HUD");
    ASSERT_TRUE(bound.remove_property_binding(ui::property::text));
    EXPECT_EQ(bound.preview().text(bound.preview_element("element_0")), "Literal");
}

/// @brief Schema history survives failed validation and tracks the exact saved revision.
TEST(view_model_document, ValidatesBeforeEditAndTracksIndependentSaveHistory)
{
    EXPECT_FALSE(view_model_document::open({"hud", {{"shown", false}, {"shown", true}}}));
    auto opened = view_model_document::open({"hud", {{"shown", false}}}, true);
    if (!opened)
    {
        FAIL() << "Expected opened";
    }

    auto& model = *opened;
    auto fields = model.definition();
    fields.fields.push_back({"shown", true});
    EXPECT_FALSE(model.replace(std::move(fields)));
    EXPECT_FALSE(model.dirty());
    EXPECT_FALSE(model.undo());
    fields = model.definition();
    fields.fields.front().initial = true;
    EXPECT_TRUE(model.replace(std::move(fields)));
    EXPECT_TRUE(model.dirty());
    model.mark_saved();
    EXPECT_TRUE(model.undo());
    EXPECT_TRUE(model.dirty());
    EXPECT_TRUE(model.redo());
    EXPECT_FALSE(model.dirty());
}
} // namespace atlas::editor::tests
