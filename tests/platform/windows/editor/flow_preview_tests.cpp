/** @file @brief The native editor composes an isolated Atlas Flow preview from a typed mount. */
#include "../../../../libs/platform/windows/editor/asset_acquisition.hpp"
#include "../../../editor_flow/fixture.hpp"
#include "../../../streaming/temporary_assets.hpp"
#include "asset_files.hpp"
#include "document_file.hpp"
#include "editor_view.hpp"
#include "flow_panel.hpp"
#include "palette_authoring.hpp"
#include <chrono>
#include <gtest/gtest.h>
#include <thread>

namespace atlas::editor::tests
{
/// @brief Freeze an unsaved catalog-backed UI document without editing its file or its owner.
TEST(flow_editor_preview, DraftMountRetainsUnsavedUiBytesWithoutCatalogWrites)
{
    streaming::tests::temporary_assets files;
    jobs::job_system jobs{1};
    const auto root = files.path().parent_path() / "content";
    auto repository = open_asset_repository(root, jobs, {});
    const std::string saved_xml = "<ui version='2' kind='menu'><element id='root'/></ui>";
    const auto bytes =
        std::make_shared<const streaming::asset_bytes>(saved_xml.begin(), saved_xml.end());
    const assets::source_locator locator{"menu", "home.xml"};
    const auto created = repository->write_authored(locator, assets::asset_type::menu,
                                                    {bytes, {}, asset_source_hash(*bytes)});
    if (!created)
    {
        FAIL() << "Expected created";
    }

    const auto ref = *created;
    const auto source = repository->locate(locator);
    const auto catalog = repository->snapshot().document();
    auto saved_mount = mount_editor_assets(*repository, root, jobs, {});
    document_workspace workspace{{*saved_mount}, make_document_storage(jobs, {})};
    const auto tab = workspace.open(source);
    auto& author = workspace.active();
    ASSERT_TRUE(author.edit_element("root",
                                    [](auto& element)
                                    {
                                        element.caption = "First draft";
                                    }));
    const auto mount = mount_editor_assets(*repository, root, jobs, {}, nullptr,
                                           [&](const auto& path)
                                           {
                                               return workspace.draft_for(path);
                                           });
    ASSERT_TRUE(author.edit_element("root",
                                    [](auto& element)
                                    {
                                        element.caption = "Later edit";
                                    }));

    const auto mount_document = ui_content::load(ref, {*mount});
    if (!mount_document)
    {
        FAIL() << "Expected mount document";
    }

    EXPECT_EQ(mount_document->elements.front().caption, "First draft");
    const auto saved_mount_document = ui_content::load(ref, {*saved_mount});
    if (!saved_mount_document)
    {
        FAIL() << "Expected saved mount document";
    }

    EXPECT_EQ(saved_mount_document->elements.front().caption, "");
    EXPECT_EQ(workspace.active_id(), tab);
    EXPECT_TRUE(author.dirty());
    EXPECT_TRUE(author.can_undo());
    EXPECT_EQ(repository->snapshot().document(), catalog);
    EXPECT_EQ(read_editor_source(source, jobs, {}), saved_xml);
    EXPECT_FALSE(std::filesystem::exists(recovery_path(source)));
}

/// @brief Real panel commands publish runtime packets without modifying either authored document.
TEST(flow_editor_preview, AppliesGraphThroughSharedStreamerAndKeepsUiAuthoringIndependent)
{
    jobs::job_system jobs{1};
    auto source = editor_flow::tests::example();
    const auto reference = source.graph.screens.front().asset;
    const std::string xml = "<ui version='2' kind='menu'><element id='root'><paint fill='true' "
                            "color-key='accent'/></element></ui>";
    assets::catalog_document catalog{reference.id.space};
    (void)assets::allocate_id(catalog);
    catalog.records.push_back({reference, {"fixture", "home.xml"}, 1, xml.size()});
    streaming::storage_mount backing;
    backing.routes.push_back({reference, 1, "home.xml", 0});
    backing.sources.emplace(
        "home.xml", streaming::memory_asset{
                        std::make_shared<const streaming::asset_bytes>(xml.begin(), xml.end())});
    auto storage = std::make_shared<streaming::catalog_streamer>(
        jobs, assets::catalog::compile(catalog), backing);
    document_session ui{new_document(), {*storage}};
    const auto original = ui_content::write_xml(ui.document());
    editor_flow::tests::memory_storage files;
    editor_flow::persistence graph{"flow.xml", source, files.adapter()};
    flow_panel panel{graph, {}};
    panel.visible = true;
    panel.bind_preview(jobs.dispatcher(), storage);
    const auto colors = std::make_shared<ui::palette_context>(default_project_palette());
    panel.bind_preview_palette(colors);
    ui::layout_engine layout{jobs.dispatcher()};
    ui::paint_engine paint{jobs.dispatcher()};
    ASSERT_TRUE(panel.execute({control_kind::flow, "preview:apply"}, ui));
    panel_plan plan;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    do
    {
        plan = {};
        plan.preview = {0, 0, 960, 500};
        panel.append(plan, layout, paint, ui);
        (void)panel.pump_preview({}, 1);
        std::this_thread::yield();
    } while ((!plan.flow_preview || plan.flow_preview->empty()) &&
             std::chrono::steady_clock::now() < deadline);

    ASSERT_TRUE(plan.flow_preview.has_value()) << panel.status();
    const auto quads = plan.flow_preview.value_or(std::vector<ui::paint_quad>{});
    ASSERT_FALSE(quads.empty()) << panel.status();
    EXPECT_EQ(quads.front().clip, (ui::layout_rect{4, 54, 704, 420}));
    auto changed = colors->snapshot()->definition();
    for (auto& swatch : changed.colors)
    {
        swatch.value = {1, 0, 0, 1};
    }

    colors->select(ui::palette::try_compile(changed));
    (void)panel.pump_preview({}, 1);
    plan = {};
    plan.preview = {0, 0, 960, 500};
    panel.append(plan, layout, paint, ui);
    const auto recolored = plan.flow_preview.value_or(std::vector<ui::paint_quad>{});
    ASSERT_FALSE(recolored.empty());
    EXPECT_EQ(recolored.front().vertices.front().color, (ui::rgba{1, 0, 0, 1}));
    changed.contract = "another.project";
    const auto incompatible = ui::palette::try_compile(changed);
    EXPECT_FALSE(panel.require_preview_palette(*incompatible));
    EXPECT_EQ(ui_content::write_xml(ui.document()), original);
    EXPECT_TRUE(files.files.empty());
    ASSERT_TRUE(panel.execute({control_kind::flow, "preview:stop"}, ui));
    EXPECT_TRUE(panel.bind_preview_palette(std::make_shared<ui::palette_context>(incompatible)));
    plan = {};
    plan.preview = {0, 0, 960, 500};
    panel.append(plan, layout, paint, ui);
    ASSERT_TRUE(plan.flow_preview.has_value());
    EXPECT_TRUE(plan.flow_preview.value_or(std::vector<ui::paint_quad>{}).empty());
}

/// @brief A preview tick between physical press and release preserves toolbar capture.
TEST(flow_editor_preview, RunningPreviewKeepsChromeCaptureUntilStopRelease)
{
    streaming::tests::temporary_assets files;
    jobs::job_system jobs{1};
    const auto root = files.path().parent_path() / "content";
    auto repository = open_asset_repository(root, jobs, {});
    const std::string xml = "<ui version='2' kind='menu'><element id='root'/></ui>";
    const auto bytes = std::make_shared<const streaming::asset_bytes>(xml.begin(), xml.end());
    auto source = editor_flow::tests::example();
    const auto created = repository->write_authored({"menu", "home.xml"}, assets::asset_type::menu,
                                                    {bytes, {}, asset_source_hash(*bytes)});
    if (!created)
    {
        FAIL() << "Expected created";
    }

    source.graph.screens.front().asset = *created;
    auto storage = mount_editor_assets(*repository, root, jobs, {});
    document_session ui{new_document(), {*storage}};
    editor_flow::tests::memory_storage persistence;
    editor_flow::persistence graph{"flow.xml", source, persistence.adapter()};
    editor_view view{ui, jobs, files.path(), {}};
    view.bind_flow(graph, repository.get());
    view.bind_flow_preview(storage);
    const auto channel = std::make_shared<accessibility::channel>();
    view.bind_accessibility(channel);
    const window::window_state bounds{960, 540, 1};
    const auto button = [](input::input_value position, float pressed)
    {
        return input::event{.device = {1, input::device_kind::pointer},
                            .control = input::pointer_control::primary,
                            .value = {pressed, 0},
                            .position = position};
    };
    const auto click = [&](input::input_value position)
    {
        (void)view.snapshot(bounds, std::array{button(position, 1.F), button(position, 0.F)});
    };
    const auto stop_enabled = [&]
    {
        const auto tree = channel->read();
        const auto found = std::ranges::find(tree->nodes(), "Stop", &accessibility::node::name);
        return found != tree->nodes().end() && found->enabled;
    };

    (void)view.snapshot(bounds, {});
    click({820, 524});
    click({775, 18});
    ASSERT_TRUE(stop_enabled());
    (void)view.snapshot(bounds, std::array{button({600, 18}, 1.F)});
    (void)view.snapshot(bounds, {});
    (void)view.snapshot(bounds, std::array{button({600, 18}, 0.F)});
    EXPECT_FALSE(stop_enabled());
    EXPECT_TRUE(persistence.files.empty());
}
} // namespace atlas::editor::tests
