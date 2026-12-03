/** @file @brief Editor generation edits retain authored sources and isolate previews. */
#include "../ui_content/generation_content_fixture.hpp"
#include "document_session.hpp"
#include "document_workspace.hpp"
#include "generation_inspector.hpp"
#include <map>

namespace atlas::editor::tests
{
/// @brief Reuse isolated catalog fixtures; every test owns its workers and storage.
using generation_editor_test = ui_content::tests::generation_content_fixture;

/// @brief A staged virtual mode converts a vertical host and remains one undoable source edit.
TEST_F(generation_editor_test, InspectorPublishesVirtualExtentsAndUndoRestoresOrdinaryHost)
{
    document_session session{ui_content::parse_xml({read("generation_host.xml")}), {*storage}};
    generation_inspector inspector;
    const auto revision = session.revision_id();
    EXPECT_TRUE(inspector.execute("virtual", session));
    EXPECT_TRUE(inspector.execute("height-up", session));
    EXPECT_EQ(session.revision_id(), revision);
    EXPECT_TRUE(inspector.execute("apply", session));
    const auto& node = session.document().elements.front();
    if (!node.generation || !node.generation->policy.virtualization)
    {
        FAIL() << "Missing virtual generation descriptor";
        return;
    }

    EXPECT_EQ(node.generation->policy.virtualization->height, 21);
    EXPECT_TRUE(std::holds_alternative<ui::scroll_layout>(node.panel));
    EXPECT_EQ(session.generation_statistics().logical, 3);
    EXPECT_EQ(session.generation_statistics().realized, 0);
    EXPECT_TRUE(session.undo());
    const auto undone = session.document().elements.front().generation;
    if (!undone)
    {
        FAIL() << "Missing ordinary generation descriptor";
        return;
    }

    EXPECT_FALSE(undone->policy.virtualization);
    EXPECT_TRUE(
        std::holds_alternative<ui::vertical_layout>(session.document().elements.front().panel));
    EXPECT_TRUE(session.redo());
    const auto redone = session.document().elements.front().generation;
    if (!redone || !redone->policy.virtualization)
    {
        FAIL() << "Missing restored virtual descriptor";
        return;
    }

    EXPECT_EQ(redone->policy.virtualization->height, 21);
    EXPECT_EQ(session.generation_height_fields(*redone), std::vector<std::string>{"width"});
}

/// @brief Invalid settings preserve the source, preview, revision and history.
TEST_F(generation_editor_test, GenerationEditIsOneUndoableSourceRevision)
{
    auto source = ui_content::parse_xml({read("generation_host.xml")});
    auto generated = source.elements.front().generation;
    if (!generated)
    {
        FAIL() << "Missing fixture generation descriptor";
        return;
    }

    source.elements.front().generation.reset();
    document_session session{source, {*storage}};
    EXPECT_EQ(session.generation_sources().size(), 1);
    EXPECT_TRUE(session.set_generation(generated));
    EXPECT_EQ(session.document().elements.size(), 1);
    EXPECT_EQ(session.generation_entries().size(), 3);
    EXPECT_FALSE(session.apply(edit_kind::add_child));
    EXPECT_FALSE(session.set_generation(generated));
    EXPECT_TRUE(session.undo());
    EXPECT_FALSE(session.document().elements.front().generation);
    EXPECT_TRUE(session.redo());
    EXPECT_EQ(session.generation_entries().size(), 3);
    const auto revision = session.revision_id();
    generated.value().collection = "unknown";
    EXPECT_THROW(session.set_generation(generated), std::invalid_argument);
    EXPECT_EQ(session.revision_id(), revision);
    EXPECT_EQ(session.generation_entries().size(), 3);
}

/// @brief Opening a widget independently presents absence without removing its item contract.
TEST_F(generation_editor_test, WidgetPreviewShowsAbsentValuesWithoutEditingTemplate)
{
    auto source = ui_content::parse_xml({read("generation_widget.xml")});
    document_session session{source, {*storage}};
    EXPECT_TRUE(session.document().item_context);
    EXPECT_EQ(session.document().elements.front().item_properties.size(), 1);
    EXPECT_EQ(session.preview().size(), 3);
    EXPECT_EQ(
        session.preview().requested(session.preview().snapshot().elements().front().target).width,
        20);
}

/// @brief Private drafts never survive a different authored revision.
TEST_F(generation_editor_test, InspectorStagesChangesUntilApplyAndResetsAfterUndo)
{
    auto source = ui_content::parse_xml({read("generation_host.xml")});
    document_session session{source, {*storage}};
    generation_inspector inspector;
    inspector.execute("toggle", session);
    const auto revision = session.revision_id();
    inspector.execute("count-up", session);
    EXPECT_EQ(session.revision_id(), revision);
    inspector.execute("apply", session);
    EXPECT_EQ(session.generation_entries().size(), 4);
    EXPECT_TRUE(session.undo());
    panel_plan plan;
    plan.inspector = {0, 0, 300, 600};
    inspector.append(plan, session);
    inspector.execute("apply", session);
    EXPECT_EQ(session.generation_entries().size(), 3);
}

/// @brief Typed assignment registers reusable inputs and history protects their references.
TEST_F(generation_editor_test, AssetAssignmentRegistersReusableTemplateAndTypedModel)
{
    auto source = ui_content::parse_xml({read("generation_host.xml")});
    source.elements.front().generation.reset();
    source.models.clear();
    source.entry_templates.clear();
    auto mount = std::shared_ptr<streaming::catalog_streamer>{storage.get(), [](auto*)
                                                              {
                                                              }};
    document_session session{source, {*storage}};
    session.assign_asset(widget_asset, mount);
    ASSERT_EQ(session.document().entry_templates.size(), 1);
    EXPECT_TRUE(session.references_asset(widget_asset));
    session.assign_asset(model_asset, mount);
    EXPECT_EQ(session.generation_sources().size(), 1);
    const auto revision = session.revision_id();
    session.assign_asset(widget_asset, mount);
    EXPECT_EQ(session.revision_id(), revision);
    EXPECT_TRUE(session.undo());
    EXPECT_TRUE(session.document().models.empty());
    EXPECT_TRUE(session.references_asset(model_asset));
}

/// @brief Persistence transports descriptors rather than materialized preview subtrees.
TEST_F(generation_editor_test, SaveReopenAndRecoveryKeepDescriptorsWithoutRealizedChildren)
{
    const auto path = std::filesystem::absolute("generation.xml").lexically_normal();
    std::map<std::filesystem::path, std::string> files;
    files[path] = read("generation_host.xml");
    document_workspace workspace{
        {*storage},
        {[&](const auto& key) -> std::optional<ui_content::document>
         {
             const auto found = files.find(key);
             return found == files.end() ? std::nullopt
                                         : std::optional{ui_content::parse_xml({found->second})};
         },
         [&](const auto& key, const auto& source)
         {
             files[key] = ui_content::write_xml(source);
         },
         [&](const auto& key)
         {
             files.erase(key);
         }}};
    (void)workspace.open(path);
    auto value = workspace.active().document().elements.front().generation;
    if (!value)
    {
        FAIL() << "Missing fixture generation descriptor";
        return;
    }

    value->policy.count = 4;
    ASSERT_TRUE(workspace.active().set_generation(value));
    workspace.checkpoint_all();
    EXPECT_EQ(ui_content::parse_xml({files.at(recovery_path(path))}).elements.size(), 1);
    workspace.reopen();
    EXPECT_EQ(workspace.active().generation_entries().size(), 3);
    ASSERT_TRUE(workspace.recover());
    EXPECT_EQ(workspace.active().generation_entries().size(), 4);
    workspace.save();
    EXPECT_FALSE(files.contains(recovery_path(path)));
    workspace.reopen();
    EXPECT_EQ(workspace.active().generation_entries().size(), 4);
    EXPECT_EQ(workspace.active().document().elements.size(), 1);
}

/// @brief Generated host ownership rejects authored drag destinations before building a candidate.
TEST_F(generation_editor_test, GeneratedHostRejectsAuthoredReparent)
{
    auto source = ui_content::parse_xml({read("generation_host.xml")});
    ui_content::element outer;
    outer.id = "outer";
    outer.panel = ui::vertical_layout{};
    source.elements.front().parent = outer.id;
    source.elements.insert(source.elements.begin(), outer);
    ui_content::element leaf;
    leaf.id = "loose";
    leaf.parent = outer.id;
    leaf.panel = ui::leaf_layout{};
    source.elements.push_back(leaf);
    document_session session{source, {*storage}};
    EXPECT_FALSE(session.can_reparent("loose", "items"));
    EXPECT_FALSE(session.reparent("loose", "items"));
}

/// @brief Settings paginate within a small inspector rather than leaking controls into other panes.
TEST_F(generation_editor_test, InspectorControlsFitTheAvailablePanel)
{
    document_session session{ui_content::parse_xml({read("generation_host.xml")}), {*storage}};
    generation_inspector inspector;
    inspector.execute("toggle", session);
    panel_plan plan;
    plan.inspector = {10, 20, 200, 230};
    inspector.append(plan, session);
    for (const auto& control : plan.controls)
    {
        EXPECT_GE(control.bounds.y, plan.inspector.y);
        EXPECT_LE(control.bounds.y + control.bounds.height,
                  plan.inspector.y + plan.inspector.height);
    }
}

/// @brief Equal local revision numbers in separate documents cannot share an inspector draft.
TEST_F(generation_editor_test, SwitchingDocumentsRetiresThePreviousDraft)
{
    auto source = ui_content::parse_xml({read("generation_host.xml")});
    document_session first{source, {*storage}};
    auto& generation = source.elements.front().generation;
    if (!generation)
    {
        FAIL() << "Missing fixture generation descriptor";
        return;
    }

    generation->policy.count = 5;
    document_session second{source, {*storage}};
    generation_inspector inspector;
    inspector.execute("count-up", first);
    inspector.execute("apply", second);
    EXPECT_EQ(first.generation_entries().size(), 3);
    EXPECT_EQ(second.generation_entries().size(), 5);
}
} // namespace atlas::editor::tests
