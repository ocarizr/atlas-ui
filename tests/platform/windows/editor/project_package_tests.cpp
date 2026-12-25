/** @file @brief Exercise project settings, transient Flow cooking and atomic publication. */
#include "../../../streaming/temporary_assets.hpp"
#include "document_file.hpp"
#include "libs/platform/windows/editor/project_package_icon.hpp"
#include "project_package.hpp"
#include <Windows.h>
#include <atlas/ui_content/palette.hpp>
#include <gtest/gtest.h>

namespace atlas::editor::tests
{
/// @brief Verify a selected icon with spaces in its name reaches the executable resources.
TEST(project_package, replaces_the_icon_in_an_executable_copy)
{
    streaming::tests::temporary_assets workspace;
    std::wstring path(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    ASSERT_GT(length, 0U);
    ASSERT_LT(length, path.size());
    path.resize(length);
    const auto executable = workspace.path().parent_path() / "Example.exe";
    const auto icon = executable.parent_path() / "Harbor Logo.ico";
    std::filesystem::copy_file(path, executable);
    std::filesystem::copy_file(ATLAS_PACKAGE_TEST_ICON, icon);
    EXPECT_FALSE(set_package_icon({.executable = executable, .icon = executable}));
    ASSERT_TRUE(set_package_icon({.executable = executable, .icon = icon}));
    const auto module = LoadLibraryExW(executable.c_str(), nullptr,
                                       LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    ASSERT_NE(module, nullptr);
    const std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> image{
        module, &FreeLibrary};
    EXPECT_NE(FindResourceW(image.get(), MAKEINTRESOURCEW(101), MAKEINTRESOURCEW(14)), nullptr);
    EXPECT_NE(FindResourceW(image.get(), MAKEINTRESOURCEW(200), MAKEINTRESOURCEW(3)), nullptr);
}

/// @brief Reject an invalid startup reference before any destination is created.
TEST(project_package, rejects_malformed_startup_flow_before_export)
{
    streaming::tests::temporary_assets workspace;
    const auto root = workspace.path().parent_path();
    const auto descriptor = root / "atlas.project.yaml";
    ASSERT_TRUE(write_editor_source(descriptor, "version: 1\n"));
    const auto project = application::load_project_descriptor(descriptor);
    if (!project)
    {
        FAIL() << "Expected project";
    }

    ASSERT_TRUE(
        write_editor_source(root / "project_package.yaml",
                            "format: 1\nname: Example\nversion: 1.0\nflow: bad-id\nprofile: "
                            "debug\ndestination: dist\nruntime: kit\nicon: ''\n"));
    EXPECT_FALSE(load_project_package_settings(*project));
    EXPECT_FALSE(std::filesystem::exists(root / "dist"));
}

/// @brief Exercise a real kit naming convention and preserve an existing package on retry.
TEST(project_package, cooks_the_editor_graph_and_preserves_existing_distributions)
{
    streaming::tests::temporary_assets workspace;
    const auto root = workspace.path().parent_path();
    const auto source = root / "content" / "ui";
    const auto kit = root / "kit";
    std::filesystem::create_directories(source);
    std::filesystem::create_directories(kit / "bin");
    constexpr std::string_view space = "018d0b95cf2673c6a0d7dd8ce5d29b23";
    const auto view = std::string{space} + ":0000000000000001";
    constexpr std::string_view ui = "<ui version='1'><element id='home'/></ui>";
    const auto descriptor = root / "atlas.project.yaml";
    write_editor_source(descriptor, "version: 1\n");
    write_editor_source(source / "home.xml", ui);
    const auto catalog = "<asset-catalog version='1' namespace='" + std::string{space} +
                         "' next-local='2'><asset id='" + view +
                         "' type='ui' root='ui' path='home.xml' revision='1' byte-size='" +
                         std::to_string(ui.size()) +
                         "' importer='raw' importer-version='1' settings-version='1'/>"
                         "</asset-catalog>";
    write_editor_source(root / "atlas.catalog.xml", catalog);
    write_editor_source(kit / "atlas.runtime", "atlas-runtime-v1\r\ndebug\r\n");
    write_editor_source(kit / "bin" / "atlas_game.exe", "runtime fixture");
    write_editor_source(kit / "bin" / "lua-c++.dll", "dependency fixture");
    write_editor_source(kit / "LICENSE", "license fixture");
    const auto project_result = application::load_project_descriptor(descriptor);
    if (!project_result)
    {
        FAIL() << "Expected project result";
    }

    const auto& project = *project_result;
    const auto initial = load_project_package_settings(project);
    if (!initial)
    {
        FAIL() << "Expected initial";
    }

    auto settings = *initial;
    settings.launch.name = "Example";
    settings.launch.version = "1.2";
    settings.runtime = kit;
    ASSERT_TRUE(save_project_package_settings(project, settings));
    const auto loaded = load_project_package_settings(project);
    if (!loaded)
    {
        FAIL() << "Expected loaded";
    }

    settings = *loaded;
    const auto graph = "<flow version='1'><region id='main' initial='home'/>"
                       "<screen id='home' region='main' asset='" +
                       view + "'/></flow>";
    const auto palette = ui::palette::try_compile({"test", {{"background", {0, 0, 0, 1}}}});
    const project_package_sources sources{graph, ui_content::write_palette_xml(*palette)};

    const auto first_cook = cook_project_content(project, settings, sources, false);
    EXPECT_TRUE(std::filesystem::is_regular_file(first_cook / "catalog_v1.xml"));
    EXPECT_TRUE(std::filesystem::is_regular_file(first_cook / "cook_index_v1.txt"));
    EXPECT_EQ(latest_project_cook(project), first_cook);
    const auto next_cook = cook_project_content(project, settings, sources, true);
    EXPECT_NE(first_cook, next_cook);
    EXPECT_EQ(latest_project_cook(project), next_cook);
    EXPECT_TRUE(cook_project_content(project, settings, {.flow = "<invalid/>", .palette = {}}, true)
                    .empty());
    EXPECT_EQ(latest_project_cook(project), next_cook);
    EXPECT_FALSE(std::filesystem::exists(settings.destination));

    EXPECT_TRUE(export_project_package(project, settings, sources).empty());
    EXPECT_FALSE(std::filesystem::exists(settings.destination));
    settings.profile = "debug";
    EXPECT_TRUE(
        export_project_package(project, settings, {.flow = "<invalid/>", .palette = {}}).empty());
    EXPECT_EQ(std::filesystem::directory_iterator{settings.destination},
              std::filesystem::directory_iterator{});
    const auto output = export_project_package(project, settings, sources);
    EXPECT_EQ(output.filename(), "Example-1.2-debug");
    EXPECT_TRUE(std::filesystem::is_regular_file(output / "Example.exe"));
    EXPECT_TRUE(std::filesystem::is_regular_file(output / "lua-c++.dll"));
    EXPECT_TRUE(std::filesystem::is_regular_file(output / "content" / "manifest.atlas"));
    const auto launch_result =
        application::read_package_launch(output / application::package_launch_file);
    if (!launch_result)
    {
        FAIL() << "Expected launch result";
    }

    const auto& launch = *launch_result;
    EXPECT_EQ(launch.name, "Example");
    EXPECT_EQ(launch.version, "1.2");
    EXPECT_EQ(launch.flow, assets::parse_id(std::string{space} + ":0000000000000002"));
    EXPECT_EQ(launch.palette, assets::parse_id(std::string{space} + ":0000000000000003"));
    EXPECT_FALSE(launch.encrypted);
    ASSERT_TRUE(project.source_root("flow"));
    EXPECT_FALSE(std::filesystem::exists(*project.source_root("flow")));
    write_editor_source(output / "keep.txt", "owned by user");
    EXPECT_TRUE(export_project_package(project, settings, sources).empty());
    jobs::job_system workers{1};
    EXPECT_EQ(read_editor_source(output / "keep.txt", workers, {}), "owned by user");
    EXPECT_EQ(latest_project_cook(project), next_cook);
    EXPECT_EQ(std::distance(std::filesystem::directory_iterator{settings.destination},
                            std::filesystem::directory_iterator{}),
              1);
}
} // namespace atlas::editor::tests
