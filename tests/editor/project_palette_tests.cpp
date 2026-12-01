/** @file @brief Transactional project palette selection preserves authoring and chrome ownership.
 */
#include "document_workspace.hpp"
#include "editor_theme.hpp"
#include <gtest/gtest.h>

namespace atlas::editor::tests
{
/// @brief One in-memory project context shared by independently owned documents.
class project_palette_test : public testing::Test
{
  protected:
    jobs::job_system workers{1}; ///< Joined after all composed previews are released.
    /// @brief Empty typed origin, independent from native storage.
    streaming::catalog_streamer storage{
        workers,
        assets::catalog::compile({assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23")}),
        {}};
    std::shared_ptr<ui::palette_context> colors =
        std::make_shared<ui::palette_context>(editor_preset("dark")); ///< Independent of chrome.
    document_storage files{[](const auto&) -> std::optional<ui_content::document>
                           {
                               return {};
                           },
                           [](const auto&, const auto&)
                           {
                           },
                           [](const auto&)
                           {
                           }}; ///< No filesystem dependency.
    document_workspace documents{{.storage = storage, .palette = colors},
                                 files}; ///< Same project context for every document.
};

/// @brief Compatible color publication preserves trees, layout revisions and document history.
TEST_F(project_palette_test, CompatibleSelectionRepaintsAllDocumentsWithoutReconstruction)
{
    const auto first = documents.create("first.xml");
    documents.active().select("element_0");
    ASSERT_TRUE(documents.active().set_color_key("accent"));
    const auto identity = documents.active().preview().snapshot().session();
    const auto revision = documents.active().revision_id();
    (void)documents.create("second.xml");
    unsigned persisted = 0;
    documents.select_palette(editor_preset("light"),
                             [&]
                             {
                                 ++persisted;
                             });
    EXPECT_EQ(persisted, 1U);
    EXPECT_EQ(documents.active().palette_context(), colors);
    documents.activate(first);
    EXPECT_EQ(documents.active().preview().snapshot().session(), identity);
    EXPECT_EQ(documents.active().revision_id(), revision);
    const auto slot = colors->snapshot()->find("accent");
    EXPECT_EQ(colors->snapshot()->color(slot), editor_preset("light")->color(slot));
}

/// @brief Missing keys in any document reject a new contract before configuration is persisted.
TEST_F(project_palette_test, IncompatibleContractIsPreflightedAcrossTheWholeWorkspace)
{
    (void)documents.create("first.xml");
    const auto second = documents.create("second.xml");
    documents.active().select("element_0");
    ASSERT_TRUE(documents.active().set_color_key("accent"));
    const auto identity = documents.active().preview().snapshot().session();
    const auto previous = colors->snapshot();
    const auto candidate = ui::palette::compile({"custom", {{"primary", {1, 0, 0, 1}}}});
    bool persisted = false;
    EXPECT_THROW(documents.select_palette(candidate,
                                          [&]
                                          {
                                              persisted = true;
                                          }),
                 std::out_of_range);
    EXPECT_FALSE(persisted);
    EXPECT_EQ(documents.active_id(), second);
    EXPECT_EQ(documents.active().preview().snapshot().session(), identity);
    EXPECT_EQ(colors->snapshot(), previous);
}

/// @brief Failed selection persistence keeps every owner on its last accepted context.
TEST_F(project_palette_test, FailedPreferenceSaveDoesNotPublishColors)
{
    (void)documents.create("first.xml");
    const auto previous = colors->snapshot();
    EXPECT_THROW(documents.select_palette(editor_preset("light"),
                                          []
                                          {
                                              throw std::runtime_error("write failed");
                                          }),
                 std::runtime_error);
    EXPECT_EQ(colors->snapshot(), previous);
    EXPECT_EQ(documents.active().palette_context(), colors);
}

/// @brief A compatible-key new contract rebuilds views atomically and is inherited by new
/// documents.
TEST_F(project_palette_test, NewContractPreservesAuthoringHistoryAndBecomesWorkspaceDefault)
{
    const auto first = documents.create("first.xml");
    ASSERT_TRUE(documents.active().set_color_key("accent"));
    const auto old_session = documents.active().preview().snapshot().session();
    const auto revision = documents.active().revision_id();
    const auto source = ui_content::write_xml(documents.active().document());
    auto definition = colors->snapshot()->definition();
    definition.contract = "project.custom";
    documents.select_palette(ui::palette::compile(definition));
    const auto context = documents.active().palette_context();
    EXPECT_NE(context, colors);
    EXPECT_NE(documents.active().preview().snapshot().session(), old_session);
    EXPECT_EQ(documents.active().revision_id(), revision);
    EXPECT_EQ(ui_content::write_xml(documents.active().document()), source);
    (void)documents.create("second.xml");
    EXPECT_EQ(documents.active().palette_context(), context);
    documents.activate(first);
    EXPECT_TRUE(documents.active().undo());
}
} // namespace atlas::editor::tests
