/** @file @brief Native asset acquisition, durable identity and authoring references. */
#include "../../../../libs/platform/windows/editor/asset_acquisition.hpp"
#include "asset_files.hpp"
#include "asset_panel.hpp"
#include "document_file.hpp"
#include "editor_view.hpp"
#include "native_asset_test_support.hpp"
#include "project_commands.hpp"
#include "project_editor.hpp"
#include <Windows.h>

namespace atlas::editor::tests
{
/// @brief A fresh project is portable, opens offline and never replaces an existing folder.
TEST_F(native_assets_test, CreatesRelocatableConsumerProject)
{
    const auto descriptor_result = create_editor_project(root, workers, {});
    if (!descriptor_result)
    {
        FAIL() << "Expected descriptor result";
    }

    const auto& descriptor = *descriptor_result;
    const auto project_result = application::load_project_descriptor(descriptor);
    if (!project_result)
    {
        FAIL() << "Expected project result";
    }

    const auto& project = *project_result;
    ASSERT_TRUE(project.area("add_ons"));
    EXPECT_TRUE(std::filesystem::is_directory(*project.area("add_ons")));
    ASSERT_TRUE(project.area("tests"));
    EXPECT_TRUE(std::filesystem::is_directory(*project.area("tests") / "lua"));
    ASSERT_TRUE(project.source_root("script"));
    EXPECT_TRUE(std::filesystem::is_directory(*project.source_root("script")));
    EXPECT_TRUE(std::filesystem::is_regular_file(root / "project.code-workspace"));
    EXPECT_TRUE(std::filesystem::is_regular_file(root / "CMakeLists.txt"));
    EXPECT_TRUE(std::filesystem::is_regular_file(root / "CMakePresets.json"));
    EXPECT_TRUE(std::filesystem::is_regular_file(root / ".git" / "index"));
    EXPECT_FALSE(create_editor_project(root, workers, {}));
    const auto relocated = root.parent_path() / "Moved Project";
    std::filesystem::rename(root, relocated);
    const auto reopened_result =
        application::load_project_descriptor(relocated / descriptor.filename());
    if (!reopened_result)
    {
        FAIL() << "Expected reopened result";
    }

    const auto& reopened = *reopened_result;
    const auto catalog = open_asset_repository(reopened, workers, {})->snapshot();
    const auto& records = catalog.document().records;
    ASSERT_EQ(records.size(), 1U);
    EXPECT_EQ(records.front().reference.type, assets::asset_type::ui);
    EXPECT_EQ(records.front().source, (assets::source_locator{"ui", "startup.xml"}));
    ASSERT_TRUE(reopened.source_root("ui"));
    const auto bytes = read_editor_source(*reopened.source_root("ui") / "startup.xml", workers, {});
    EXPECT_EQ(records.front().byte_size, bytes.size());
    auto parsed_startup = ui_content::parse_xml({bytes, "startup.xml"});
    if (!parsed_startup)
    {
        FAIL() << "Expected parsed startup";
    }

    const auto& startup = *parsed_startup;
    ASSERT_FALSE(startup.elements.empty());
    EXPECT_TRUE(startup.elements.front().paint.fill);
    EXPECT_TRUE(std::filesystem::is_regular_file(relocated / "src" / "main.cpp"));
}

/// @brief Open the Add menu without starting acquisition or selecting a file.
TEST_F(native_assets_test, ContentDockOpensAddChoicesWithoutPickingAFile)
{
    auto repository = open_asset_repository(root, workers, {});
    asset_panel panel{*repository, root};
    constexpr ui::layout_rect bounds{0, 0, 720, 280};
    panel_plan initial;
    panel.append_dock(initial, bounds);
    const auto add = std::ranges::find(initial.controls, "+", &control::label);
    ASSERT_NE(add, initial.controls.end());
    ASSERT_TRUE(panel.execute(add->action, nullptr, workers, {}));
    panel_plan opened;
    panel.append_dock(opened, bounds);
    EXPECT_NE(std::ranges::find(opened.controls, "Import external asset", &control::label),
              opened.controls.end());
    EXPECT_NE(std::ranges::find(opened.controls, "Create material", &control::label),
              opened.controls.end());
    EXPECT_NE(std::ranges::find(opened.controls, "Create shader", &control::label),
              opened.controls.end());
    EXPECT_FALSE(repository->busy());
    EXPECT_TRUE(repository->snapshot().document().records.empty());
}

/// @brief Toggle type selection through the accessibility channel.
TEST_F(native_assets_test, ContentTypeCheckboxesExposeAndToggleTheirCheckedState)
{
    auto repository = open_asset_repository(root, workers, {});
    const auto mount = mount_editor_assets(repository->snapshot(), root, workers, {});
    document_session document{new_document(), {*mount}, mount};
    editor_view view{document, workers, files.path(), {}};
    view.enable_workspace_shell();
    view.bind_assets(*repository, root);
    auto channel = std::make_shared<accessibility::channel>();
    view.bind_accessibility(channel);
    const window::window_state state{1280, 900, 1};
    (void)view.snapshot(state, {});

    const auto invoke = [&](std::string_view label, bool checked)
    {
        const auto snapshot = channel->read();
        const auto found = std::ranges::find(snapshot->nodes(), label, &accessibility::node::name);
        ASSERT_NE(found, snapshot->nodes().end());
        EXPECT_EQ(found->checked, checked);
        ASSERT_TRUE(found->invoke);
        ASSERT_TRUE(channel->request({found->id, accessibility::action::invoke}));
        (void)view.snapshot(state, {});
    };
    invoke("Filters", false);
    invoke("[ ] texture", false);
    invoke("[x] texture", true);
    invoke("[ ] texture", false);
}

/// @brief Distinguish loose files and keep searches within the selected branch.
TEST_F(native_assets_test, ContentDockScopesSearchAndDistinguishesLooseFiles)
{
    write_editor_source(files.path(), "abc");
    auto repository = open_asset_repository(root, workers, {});
    repository->begin(
        {files.path(), {"texture", "buttons/primary.png"}, assets::asset_type::texture});
    ASSERT_TRUE(finish(*repository));
    repository->begin(
        {files.path(), {"texture", "other/primary.png"}, assets::asset_type::texture});
    ASSERT_TRUE(finish(*repository));
    write_editor_source(root / "texture/buttons/secondary.png", "unregistered");
    write_editor_source(root / "texture/buttons/notes.txt", "unsupported");
    asset_panel panel{*repository, root};
    constexpr ui::layout_rect bounds{0, 0, 720, 520};
    const auto click = [&](std::string_view name)
    {
        panel_plan plan;
        panel.append_dock(plan, bounds);
        const auto control = std::ranges::find(plan.controls, name, &editor::control::label);
        ASSERT_NE(control, plan.controls.end());
        ASSERT_TRUE(panel.execute(control->action, nullptr, workers, {}));
    };
    click("texture/");
    click("buttons/");
    panel_plan before;
    panel.append_dock(before, bounds);
    const auto has = [](const auto& plan, std::string_view name)
    {
        return std::ranges::find(plan.controls, name, &control::label) != plan.controls.end();
    };
    EXPECT_TRUE(has(before, "texture/buttons/primary.png"));
    EXPECT_TRUE(has(before, "Unregistered: texture/buttons/secondary.png"));
    EXPECT_TRUE(has(before, "Unsupported: texture/buttons/notes.txt"));
    EXPECT_FALSE(has(before, "texture/other/primary.png"));

    for (const auto letter : std::string_view{"name-glob:pri*.png"})
    {
        const input::event event{.kind = input::event_kind::text_input,
                                 .control = static_cast<unsigned>(letter)};
        ASSERT_TRUE(panel.search_input({&event, 1}));
    }

    panel_plan filtered;
    panel.append_dock(filtered, bounds);
    EXPECT_TRUE(has(filtered, "texture/buttons/primary.png"));
    EXPECT_FALSE(has(filtered, "Unregistered: texture/buttons/secondary.png"));
    EXPECT_FALSE(has(filtered, "texture/other/primary.png"));
}

/// @brief Keep typed destinations, cancellation, and collisions inside the catalog transaction.
TEST_F(native_assets_test, ContentImportUsesTypedFolderAndPreservesBytesOnRejection)
{
    const auto source = files.path().parent_path() / "icon.png";
    write_editor_source(source, "new");
    auto repository = open_asset_repository(root, workers, {});
    std::filesystem::create_directories(root / "texture/buttons");
    const auto import_result = plan_content_import(*repository, "texture/buttons", source);
    if (!import_result)
    {
        FAIL() << "Expected import result";
    }

    const auto& import = *import_result;
    EXPECT_EQ(import.target, (assets::source_locator{"texture", "buttons/icon.png"}));
    EXPECT_FALSE(plan_content_import(*repository, "", source));
    EXPECT_FALSE(plan_content_import(*repository, "material", source));
    EXPECT_FALSE(plan_content_import(*repository, "texture/../../outside", source));
    EXPECT_FALSE(list_editor_content(root, "texture/.. /.. /outside"));
    const auto outside = root.parent_path() / "outside/icon.png";
    EXPECT_FALSE(std::filesystem::exists(outside));
    const auto destination = root / "texture/buttons/icon.png";
    EXPECT_FALSE(std::filesystem::exists(destination));
    repository->begin(import);
    repository->cancel();
    EXPECT_FALSE(finish(*repository));
    EXPECT_FALSE(std::filesystem::exists(destination));
    write_editor_source(destination, "existing");
    EXPECT_FALSE(plan_content_import(*repository, "texture/buttons", source));
    EXPECT_EQ(read_editor_source(destination, workers, {}), "existing");
    EXPECT_TRUE(repository->snapshot().document().records.empty());
}

/// @brief Reject linked folders without writing into their external targets.
TEST_F(native_assets_test, ContentBrowserCannotTraverseDirectoryLinks)
{
    auto repository = open_asset_repository(root, workers, {});
    const auto outside = root.parent_path() / "outside";
    const auto link = root / "texture/elsewhere";
    const auto source = root.parent_path() / "incoming.png";
    std::filesystem::create_directories(outside);
    write_editor_source(outside / "private.png", "outside");
    write_editor_source(source, "incoming");
    if (CreateSymbolicLinkW(link.c_str(), outside.c_str(),
                            SYMBOLIC_LINK_FLAG_DIRECTORY |
                                SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) == 0)
    {
        const auto error = GetLastError();
        ASSERT_TRUE(error == ERROR_PRIVILEGE_NOT_HELD || error == ERROR_ACCESS_DENIED)
            << "CreateSymbolicLinkW error " << error;
        GTEST_SKIP() << "This Windows process cannot create symbolic links";
    }

    EXPECT_FALSE(list_editor_content(root, "texture/elsewhere"));
    EXPECT_FALSE(plan_content_import(*repository, "texture/elsewhere", source));
    const auto listing_result = list_editor_content(root, "texture");
    if (!listing_result)
    {
        FAIL() << "Expected listing result";
    }

    const auto& listing = *listing_result;
    EXPECT_TRUE(listing.entries.empty());
    EXPECT_FALSE(std::filesystem::exists(outside / "incoming.png"));
    EXPECT_EQ(read_editor_source(outside / "private.png", workers, {}), "outside");
    EXPECT_TRUE(repository->snapshot().document().records.empty());
}

/// @brief Browse and import through logical keys mapped to the project's actual directories.
TEST_F(native_assets_test, ContentDockUsesConfiguredTextureAndApplicationScriptFolders)
{
    std::filesystem::create_directory(root);
    const auto project_result = application::parse_project_descriptor(
        "version: 1\ncontent: {textures: sources/images, application_scripts: sources/game}\n",
        root / "atlas.project.yaml");
    if (!project_result)
    {
        FAIL() << "Expected project result";
    }

    const auto& project = *project_result;
    auto repository = open_asset_repository(project, workers, {});
    ASSERT_TRUE(project.source_root("texture"));
    const auto folder = *project.source_root("texture") / "icons";
    std::filesystem::create_directory(folder);
    write_editor_source(folder / "loose.png", "unregistered texture");
    ASSERT_TRUE(project.source_root("application_script"));
    const auto script = *project.source_root("application_script") / "boot.lua";
    write_editor_source(script, "return {}");

    asset_panel panel{*repository, project.root()};
    constexpr ui::layout_rect bounds{0, 0, 720, 600};
    const auto click_folder = [&](std::string_view path)
    {
        panel_plan plan;
        panel.append_dock(plan, bounds);
        const auto command = "folder:" + std::string{path};
        const auto found = std::ranges::find_if(plan.controls,
                                                [&](const control& item)
                                                {
                                                    return item.action.target == command;
                                                });
        ASSERT_NE(found, plan.controls.end());
        ASSERT_TRUE(panel.execute(found->action, nullptr, workers, {}));
    };
    click_folder("texture");
    click_folder("texture/icons");
    EXPECT_EQ(locate_content_folder(project.root(), "texture/icons", &project), folder);
    panel_plan plan;
    panel.append_dock(plan, bounds);
    EXPECT_NE(
        std::ranges::find(plan.controls, "Unregistered: texture/icons/loose.png", &control::label),
        plan.controls.end());

    const auto incoming = root.parent_path() / "new.png";
    write_editor_source(incoming, "new texture");
    const auto import_result = plan_content_import(*repository, "texture/icons", incoming);
    if (!import_result)
    {
        FAIL() << "Expected import result";
    }

    const auto& import = *import_result;
    EXPECT_EQ(repository->locate(import.target), folder / "new.png");
    repository->begin(import);
    ASSERT_TRUE(finish(*repository));
    EXPECT_TRUE(std::filesystem::is_regular_file(folder / "new.png"));
    EXPECT_FALSE(std::filesystem::exists(project.root() / "texture"));

    click_folder("");
    click_folder("application_script");
    panel_plan scripts;
    panel.append_dock(scripts, bounds);
    EXPECT_NE(std::ranges::find(scripts.controls, "Unregistered: application_script/boot.lua",
                                &control::label),
              scripts.controls.end());
    const auto registration_result = plan_content_import(*repository, "application_script", script);
    if (!registration_result)
    {
        FAIL() << "Expected registration result";
    }

    const auto& registration = *registration_result;
    EXPECT_EQ(registration.type, assets::asset_type::script);
    EXPECT_FALSE(registration.copy);
    EXPECT_EQ(repository->locate(registration.target), script);
}

/// @brief Import through configured roots and stream the same identities after relocation.
TEST_F(native_assets_test, ProjectCatalogUsesConfiguredRootsAndPreservesIdsAfterMoving)
{
    std::filesystem::create_directory(root);
    const auto descriptor = root / "atlas.project.yaml";
    write_editor_source(descriptor, "version: 1\ncontent: {textures: source/images}\n");
    write_editor_source(files.path(), "abc");
    const auto script = root.parent_path() / "entry.lua";
    write_editor_source(script, "return {}");
    assets::asset_ref reference;
    assets::asset_ref application_script;
    {
        const auto project_result = application::load_project_descriptor(descriptor);
        if (!project_result)
        {
            FAIL() << "Expected project result";
        }

        const auto& project = *project_result;
        auto repository = open_asset_repository(project, workers, {});
        repository->begin(
            {files.path(), {"texture", "icons/icon.bin"}, assets::asset_type::texture});
        ASSERT_TRUE(finish(*repository));
        reference = repository->snapshot().document().records.front().reference;
        repository->begin(
            {script, {"application_script", "entry.lua"}, assets::asset_type::script});
        ASSERT_TRUE(finish(*repository));
        application_script = repository->snapshot().document().records.back().reference;
        ASSERT_TRUE(project.source_root("texture"));
        EXPECT_EQ(
            read_editor_source(*project.source_root("texture") / "icons/icon.bin", workers, {}),
            "abc");
        EXPECT_FALSE(std::filesystem::exists(root / "texture"));
    }

    const auto moved = root.parent_path() / "relocated";
    std::filesystem::rename(root, moved);
    const auto project_result = application::load_project_descriptor(moved / descriptor.filename());
    if (!project_result)
    {
        FAIL() << "Expected project result";
    }

    const auto& project = *project_result;
    auto repository = open_asset_repository(project, workers, {});
    const auto mount = mount_editor_assets(*repository, project.root(), workers, {});
    const auto reference_info = mount->try_describe(reference);
    ASSERT_TRUE(reference_info.has_value());
    EXPECT_EQ(reference_info.value_if()->byte_size, 3U);
    const auto application_script_info = mount->try_describe(application_script);
    ASSERT_TRUE(application_script_info.has_value());
    EXPECT_EQ(application_script_info.value_if()->byte_size, 9U);
    std::string read;
    mount
        ->read({reference, 0, 3},
               [&](auto, auto result)
               {
                   const auto& bytes =
                       *std::get<std::shared_ptr<const streaming::asset_bytes>>(result);
                   read.assign(bytes.begin(), bytes.end());
               })
        .get();
    EXPECT_EQ(read, "abc");
}

/// @brief Reject a mismatched catalog before startup and prevent writes into engine paths.
TEST_F(native_assets_test, InvalidCatalogRootDoesNotProvisionProjectOrAllowDocumentWrites)
{
    std::filesystem::create_directory(root);
    const auto project_result =
        application::parse_project_descriptor("version: 1", root / "atlas.project.yaml");
    if (!project_result)
    {
        FAIL() << "Expected project result";
    }

    const auto& project = *project_result;
    assets::catalog_document draft{assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23")};
    draft.records.push_back(
        {{assets::allocate_id(draft), assets::asset_type::texture}, {"shader", "pixel.hlsl"}});
    const auto metadata = assets::write_xml(assets::catalog::compile(draft));
    ASSERT_TRUE(project.catalog());
    write_editor_source(*project.catalog(), metadata);
    EXPECT_FALSE(open_asset_repository(project, workers, {}));
    EXPECT_FALSE(std::filesystem::exists(root / "content"));
    ASSERT_TRUE(project.catalog());
    EXPECT_EQ(read_editor_source(*project.catalog(), workers, {}), metadata);

    const auto outside = root / "vendor/atlas/external.xml";
    const auto storage = make_project_document_storage(project, workers, {});
    EXPECT_FALSE(storage.write(outside, new_document()));
    EXPECT_FALSE(std::filesystem::exists(root / "vendor"));
}

/// @brief Place a project widget by catalog identity and keep its scope outside authored rows.
TEST_F(native_assets_test, DesignerPlacesProjectWidgetByReference)
{
    write_editor_source(files.path(),
                        R"(<ui version="2" kind="widget">
                             <element id="badge" panel="leaf" width="32" height="16">
                               <paint fill="true"/>
                             </element>
                           </ui>)");
    auto repository = open_asset_repository(root, workers, {});
    repository->begin({files.path(), {"widget", "badge.xml"}, assets::asset_type::widget});
    ASSERT_TRUE(finish(*repository));
    const auto reference = repository->snapshot().document().records.front().reference;
    auto mount = mount_editor_assets(repository->snapshot(), root, workers, {});
    document_session document{new_document(), {*mount}, mount};
    editor_view view{document, workers, files.path(), {}};
    view.enable_workspace_shell();
    view.bind_assets(*repository, root);
    auto channel = std::make_shared<accessibility::channel>();
    view.bind_accessibility(channel);
    const window::window_state state{1280, 900, 1};
    const auto invoke = [&](std::string_view label)
    {
        (void)view.snapshot(state, {});
        const auto snapshot = channel->read();
        const auto found = std::ranges::find(snapshot->nodes(), label, &accessibility::node::name);
        ASSERT_NE(found, snapshot->nodes().end());
        ASSERT_TRUE(channel->request({found->id, accessibility::action::invoke}));
        (void)view.snapshot(state, {});
    };

    invoke("Project widgets");
    invoke("Add widget badge.xml");
    ASSERT_EQ(document.document().elements.size(), 3U);
    EXPECT_EQ(document.document().elements.back().widget, reference);
    EXPECT_EQ(document.preview().size(), 4U);
    EXPECT_TRUE(document.references_asset(reference));
    EXPECT_FALSE(document.insert_element(element_type::visual, document.selected()));
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(document.document().elements.size(), 2U);
    EXPECT_TRUE(document.references_asset(reference));
    ASSERT_TRUE(document.redo());
    EXPECT_EQ(document.document().elements.back().widget, reference);
}

/// @brief A replacement between worker completion and owner collection cannot publish old metadata.
TEST_F(native_assets_test, SourceReplacementAfterReadyInvalidatesPreparedImport)
{
    write_editor_source(files.path(), "abc");
    auto read = acquire_editor_asset(files.path(), assets::asset_type::texture, workers, {});
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    while (!read->ready() && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::yield();
    }

    ASSERT_TRUE(read->ready());
    const auto replacement = files.path().parent_path() / "incoming.bin";
    write_editor_source(replacement, "xyz");
    std::filesystem::rename(replacement, files.path());
    EXPECT_EQ(read->take().issue, inspection_issue::source_changed);
}

/// @brief Equal-length source changes are fingerprinted and reopening preserves typed identity.
TEST_F(native_assets_test, ImportsReopensRefreshesAndRetainsMoveRecovery)
{
    write_editor_source(files.path(), "abc");
    auto repository = open_asset_repository(root, workers, {});
    repository->begin({files.path(), {"texture", "icon.bin"}, assets::asset_type::texture});
    ASSERT_TRUE(finish(*repository));
    const auto record = repository->snapshot().document().records.front();
    EXPECT_EQ(record.source_hash,
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    auto reopened = open_asset_repository(root, workers, {});
    EXPECT_EQ(reopened->snapshot().document().records.front().reference, record.reference);
    write_editor_source(root / "texture/icon.bin", "xyz");
    reopened->begin({{}, record.source, record.reference.type, record.reference, false});
    ASSERT_TRUE(finish(*reopened));
    EXPECT_NE(reopened->snapshot().document().records.front().source_hash, record.source_hash);
    reopened->begin({root / "texture/icon.bin",
                     {"texture", "nested/moved.bin"},
                     record.reference.type,
                     record.reference});
    ASSERT_TRUE(finish(*reopened));
    EXPECT_TRUE(document_exists(root / "texture/icon.bin"));
    EXPECT_TRUE(document_exists(root / "texture/nested/moved.bin"));
    ASSERT_TRUE(reopened->undo());
    EXPECT_EQ(reopened->snapshot().document().records.front().source.path, "icon.bin");
    ASSERT_TRUE(reopened->redo());
    EXPECT_EQ(reopened->snapshot().document().records.front().source.path, "nested/moved.bin");
}

/// @brief A ready cancellation cannot publish, and an occupied destination is never overwritten.
TEST_F(native_assets_test, CancellationAndCollisionsPreserveSources)
{
    write_editor_source(files.path(), "abc");
    auto repository = open_asset_repository(root, workers, {});
    repository->begin({files.path(), {"texture", "cancelled.bin"}, assets::asset_type::texture});
    repository->cancel();
    EXPECT_FALSE(finish(*repository));
    EXPECT_FALSE(document_exists(root / "texture/cancelled.bin"));
    write_editor_source(root / "texture/occupied.bin", "original");
    EXPECT_FALSE(repository->begin(
        {files.path(), {"texture", "occupied.bin"}, assets::asset_type::texture}));
    EXPECT_EQ(read_editor_source(root / "texture/occupied.bin", workers, {}), "original");
    EXPECT_TRUE(repository->snapshot().document().records.empty());
}

/// @brief Assignment uses stable references and protects live document undo history from removal.
TEST_F(native_assets_test, PanelAssignsReferencesAndProtectsDocumentHistory)
{
    write_editor_source(files.path(), "abc");
    auto repository = open_asset_repository(root, workers, {});
    repository->begin({files.path(), {"texture", "icon.bin"}, assets::asset_type::texture});
    ASSERT_TRUE(finish(*repository));
    const auto ref = repository->snapshot().document().records.front().reference;
    const auto mount = mount_editor_assets(repository->snapshot(), root, workers, {});
    document_workspace documents{{*mount}, make_document_storage(workers, {})};
    (void)documents.create(files.path().parent_path() / "menu.xml");
    asset_panel panel{*repository, root};
    ASSERT_TRUE(panel.execute({control_kind::assets_type, {}}, &documents, workers, {}));
    // Select by stable identity after cycling from UI through the other content categories.
    for (int i = 0; i < 3; ++i)
    {
        ASSERT_TRUE(panel.execute({control_kind::assets_type, {}}, &documents, workers, {}));
    }

    ASSERT_TRUE(panel.execute({control_kind::assets_select, assets::format_id(ref.id)}, &documents,
                              workers, {}));
    ASSERT_TRUE(panel.execute({control_kind::assets_assign, {}}, &documents, workers, {}));
    EXPECT_TRUE(documents.references_asset(ref));
    EXPECT_FALSE(panel.execute({control_kind::assets_undo, {}}, &documents, workers, {}));
    documents.save();
    EXPECT_NE(read_editor_source(documents.path(), workers, {}).find(assets::format_id(ref.id)),
              std::string::npos);
    EXPECT_FALSE(panel.execute({control_kind::assets_remove, {}}, &documents, workers, {}));
    ASSERT_TRUE(documents.active().undo());
    EXPECT_TRUE(documents.references_asset(ref));
    EXPECT_TRUE(documents.refresh_assets(mount));
}

/// @brief Failed durable publication cannot expose or retain a half-imported source.
TEST_F(native_assets_test, LockedCatalogRollsBackSourceAndReopensPreviousSnapshot)
{
    write_editor_source(files.path(), "abc");
    auto repository = open_asset_repository(root, workers, {});
    const auto before = assets::write_xml(repository->snapshot());
    const auto handle = CreateFileW((root / "catalog.xml").c_str(), GENERIC_READ, FILE_SHARE_READ,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(handle, INVALID_HANDLE_VALUE);
    const auto release = [](void* value)
    {
        (void)CloseHandle(value);
    };
    const std::unique_ptr<void, decltype(release)> lock{handle, release};
    repository->begin({files.path(), {"texture", "candidate.bin"}, assets::asset_type::texture});
    EXPECT_FALSE(finish(*repository));
    EXPECT_FALSE(document_exists(root / "texture/candidate.bin"));
    EXPECT_EQ(assets::write_xml(repository->snapshot()), before);
    auto reopened = open_asset_repository(root, workers, {});
    EXPECT_EQ(assets::write_xml(reopened->snapshot()), before);
}

/// @brief The browser is reachable through normal Atlas pointer dispatch and retains old packets.
TEST_F(native_assets_test, AtlasToolbarOpensTheAssetBrowser)
{
    auto repository = open_asset_repository(root, workers, {});
    const auto mount = mount_editor_assets(repository->snapshot(), root, workers, {});
    document_workspace documents{{*mount}, make_document_storage(workers, {})};
    (void)documents.create(files.path().parent_path() / "menu.xml");
    editor_view view{documents, workers, {}};
    view.bind_assets(*repository, root);
    const auto before = view.snapshot({960, 540, 1}, {});
    if (!before)
    {
        FAIL() << "Expected before";
    }

    const auto retained_count = before->quads.size();
    const std::array events{input::event{.device = {1, input::device_kind::pointer},
                                         .control = input::pointer_control::primary,
                                         .value = {1, 0},
                                         .position = {920, 520}},
                            input::event{.device = {1, input::device_kind::pointer},
                                         .control = input::pointer_control::primary,
                                         .position = {920, 520}}};
    const auto browser = view.snapshot({960, 540, 1}, events);
    if (!browser)
    {
        FAIL() << "Expected browser";
    }

    EXPECT_GT(browser->quads.size(), retained_count);
    EXPECT_EQ(before->quads.size(), retained_count);
    EXPECT_TRUE(browser->atlas);
}

/// @brief Losing an entire typed source folder remains recoverable through relink.
TEST_F(native_assets_test, MissingTypeFolderCanBeRelinkedWithoutChangingIdentity)
{
    write_editor_source(files.path(), "abc");
    auto repository = open_asset_repository(root, workers, {});
    repository->begin({files.path(), {"texture", "icon.bin"}, assets::asset_type::texture});
    ASSERT_TRUE(finish(*repository));
    const auto record = repository->snapshot().document().records.front();
    ASSERT_TRUE(std::filesystem::remove(root / "texture/icon.bin"));
    ASSERT_TRUE(std::filesystem::remove(root / "texture"));
    EXPECT_TRUE(repository->browse(record.reference.type).front().missing);
    repository->begin({files.path(), record.source, record.reference.type, record.reference});
    ASSERT_TRUE(finish(*repository));
    EXPECT_EQ(repository->snapshot().document().records.front().reference, record.reference);
    EXPECT_FALSE(repository->browse(record.reference.type).front().missing);
}

/// @brief A malformed ViewModel cannot publish a file, identity or localization diagnostic.
TEST_F(native_assets_test, RejectsMalformedViewModelBeforePublication)
{
    write_editor_source(files.path(), "<bad/>");
    auto repository = open_asset_repository(root, workers, {});
    repository->begin({files.path(), {"view_model", "bad.xml"}, assets::asset_type::view_model});
    inspection_issue issue{};
    EXPECT_FALSE(finish(*repository, &issue));
    EXPECT_EQ(issue, inspection_issue::invalid_view_model);
    EXPECT_FALSE(repository->busy());
    EXPECT_FALSE(document_exists(root / "view_model/bad.xml"));
    EXPECT_TRUE(repository->snapshot().document().records.empty());
}

/// @brief Import interprets explicit UI types and rejects a catalog/source role disagreement.
TEST_F(native_assets_test, ImportsTypedMenuAndRejectsWrongPresentationKind)
{
    write_editor_source(files.path(), "<ui version='2' kind='menu'><element id='root'/></ui>");
    auto repository = open_asset_repository(root, workers, {});
    repository->begin({files.path(), {"menu", "settings.xml"}, assets::asset_type::menu});
    ASSERT_TRUE(finish(*repository));
    const auto record = repository->snapshot().document().records.front();
    EXPECT_EQ(record.reference.type, assets::asset_type::menu);
    auto reopened = open_asset_repository(root, workers, {});
    EXPECT_EQ(reopened->snapshot().document().records.front().reference, record.reference);
    repository->begin({files.path(), {"popup", "incorrect.xml"}, assets::asset_type::popup});
    inspection_issue issue{};
    EXPECT_FALSE(finish(*repository, &issue));
    EXPECT_EQ(issue, inspection_issue::presentation_mismatch);
    EXPECT_FALSE(repository->busy());
    EXPECT_FALSE(document_exists(root / "popup/incorrect.xml"));
    EXPECT_EQ(repository->snapshot().document().records.size(), 1U);
}

/// @brief Drag assignment resolves the offered identity rather than depending on browser selection.
TEST_F(native_assets_test, DragAssignmentIsOneUndoAndPreservesSourceFiles)
{
    write_editor_source(files.path(), "abc");
    auto repository = open_asset_repository(root, workers, {});
    repository->begin({files.path(), {"texture", "icon.bin"}, assets::asset_type::texture});
    ASSERT_TRUE(finish(*repository));
    const auto reference = repository->snapshot().document().records.front().reference;
    const auto mount = mount_editor_assets(repository->snapshot(), root, workers, {});
    document_session document{new_document(), {*mount}, mount};
    document.mark_saved();
    asset_panel panel{*repository, root};
    const auto before = ui_content::write_xml(document.document());
    EXPECT_FALSE(panel.drop(assets::asset_id{}, "element_0", document, workers, {}));
    EXPECT_EQ(ui_content::write_xml(document.document()), before);
    EXPECT_FALSE(document.can_undo());
    panel.drop(reference.id, "element_0", document, workers, {});
    EXPECT_EQ(document.document().elements.back().texture, reference);
    EXPECT_EQ(document.selected(), "root");
    EXPECT_EQ(read_editor_source(root / "texture/icon.bin", workers, {}), "abc");
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(ui_content::write_xml(document.document()), before);
    EXPECT_FALSE(document.can_undo());
    EXPECT_FALSE(document.dirty());
}

} // namespace atlas::editor::tests
