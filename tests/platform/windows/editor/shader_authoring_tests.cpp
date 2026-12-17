/** @file @brief Native authoring, reference pixels and external source resolution for HLSL. */
#include "asset_panel.hpp"
#include "document_file.hpp"
#include "native_asset_test_support.hpp"
#include <atlas/ui_renderer/paint_renderer.hpp>

namespace atlas::editor::tests
{
/// @brief Create an editable shader only after confirming an authorized name and destination.
TEST_F(native_assets_test, ContentDockCreatesCompilableShaderInCurrentFolder)
{
    auto repository = open_asset_repository(root, workers, {});
    std::filesystem::create_directories(root / "shader/buttons");
    asset_panel panel{*repository, root};
    constexpr ui::layout_rect bounds{0, 0, 720, 600};
    const auto click = [&](std::string_view label)
    {
        panel_plan plan;
        panel.append_dock(plan, bounds);
        const auto control = std::ranges::find(plan.controls, label, &editor::control::label);
        ASSERT_NE(control, plan.controls.end());
        ASSERT_TRUE(control->enabled);
        ASSERT_TRUE(panel.execute(control->action, nullptr, workers, {}));
    };
    const auto name = [&](std::string_view value)
    {
        for (const unsigned char letter : value)
        {
            const input::event event{.kind = input::event_kind::text_input, .control = letter};
            ASSERT_TRUE(panel.search_input({&event, 1}));
        }
    };

    ASSERT_NO_FATAL_FAILURE(click("shader/"));
    ASSERT_NO_FATAL_FAILURE(click("buttons/"));
    ASSERT_NO_FATAL_FAILURE(click("+"));
    ASSERT_NO_FATAL_FAILURE(click("Create shader"));
    name("button_glow");
    ASSERT_NO_FATAL_FAILURE(click("Cancel"));
    EXPECT_TRUE(repository->snapshot().document().records.empty());
    const auto destination = root / "shader/buttons/button_glow.hlsl";
    EXPECT_FALSE(std::filesystem::exists(destination));

    ASSERT_NO_FATAL_FAILURE(click("+"));
    ASSERT_NO_FATAL_FAILURE(click("Create shader"));
    name("button_glow");
    ASSERT_NO_FATAL_FAILURE(click("Create"));
    const auto created = repository->snapshot();
    ASSERT_EQ(created.document().records.size(), 1U);
    const auto& record = created.document().records.front();
    EXPECT_EQ(record.reference.type, assets::asset_type::shader);
    EXPECT_EQ(record.source, (assets::source_locator{"shader", "buttons/button_glow.hlsl"}));
    const auto source = read_editor_source(destination, workers, {});
    EXPECT_FALSE(
        ui_renderer::reflect_material_parameters({1, ui::material_kind::shape, source}).empty());

    ASSERT_NO_FATAL_FAILURE(click("+"));
    ASSERT_NO_FATAL_FAILURE(click("Create shader"));
    name("button_glow");
    ASSERT_NO_FATAL_FAILURE(click("Create"));
    EXPECT_EQ(assets::write_xml(repository->snapshot()), assets::write_xml(created));
    EXPECT_EQ(read_editor_source(destination, workers, {}), source);

    renderer::device graphics{{renderer::adapter_preference::software}};
    renderer::resource_store resources{graphics};
    renderer::pass_renderer passes{resources};
    ui_renderer::paint_renderer painter{resources, passes};
    const auto target = resources.create_texture({16, 16, renderer::texture_role::color_target});
    ui::paint_quad quad;
    quad.bounds = quad.clip = {0, 0, 16, 16};
    constexpr std::array<ui::layout_point, 6> uv{{{0, 0}, {1, 0}, {0, 1}, {0, 1}, {1, 0}, {1, 1}}};
    for (std::size_t i = 0; i < uv.size(); ++i)
    {
        quad.vertices.at(i) = {{uv.at(i).x * 16, uv.at(i).y * 16}, uv.at(i), {1, 1, 1, 1}};
    }

    painter.register_shader({1, ui::material_kind::shape, source});
    quad.material = ui::material_style{.kind = ui::material_kind::shape, .shader = 1};
    resources.wait(painter.submit_quads({quad.bounds, std::span{&quad, 1}}, target, {16, 16}));
    const auto pixels = resources.readback(target);
    const auto left = (8U * 16 + 2) * 4;
    const auto right = (8U * 16 + 13) * 4;
    EXPECT_LT(pixels.at(left), pixels.at(right));
    EXPECT_EQ(pixels.at(right + 3), std::byte{255});
}

/// @brief Code receives the current registered locator and workspace as separate paths.
TEST_F(native_assets_test, OpensMovedShaderInItsProjectCodeWorkspace)
{
    const auto project_root = root.parent_path() / "Project With Spaces";
    std::filesystem::create_directory(project_root);
    const auto descriptor = project_root / "atlas.project.yaml";
    write_editor_source(descriptor, "version: 1\n");
    write_editor_source(project_root / "project.code-workspace",
                        "{\"folders\":[{\"path\":\".\"}]}");
    const auto project = application::load_project_descriptor(descriptor);
    auto repository = open_asset_repository(project, workers, {});
    const auto shader = create_material_shader(*repository, {"shader", "old.hlsl"});
    const auto previous = project.source_root("shader") / "old.hlsl";
    repository->begin({previous, {"shader", "moved.hlsl"}, shader.type, shader});
    ASSERT_TRUE(finish(*repository));

    std::vector<std::filesystem::path> arguments;
    asset_panel panel{*repository, project_root, [&](std::span<const std::filesystem::path> paths)
                      {
                          arguments.assign(paths.begin(), paths.end());
                      }};
    ASSERT_TRUE(panel.execute({control_kind::assets_open, assets::format_id(shader.id)}, nullptr,
                              workers, {}));
    const auto moved = project.source_root("shader") / "moved.hlsl";
    EXPECT_EQ(arguments, (std::vector{project_root / "project.code-workspace", moved}));
    arguments.clear();
    ASSERT_TRUE(std::filesystem::remove(moved));
    EXPECT_THROW(panel.execute({control_kind::assets_open, assets::format_id(shader.id)}, nullptr,
                               workers, {}),
                 std::invalid_argument);
    EXPECT_TRUE(arguments.empty());
}

/// @brief Rejected HLSL refreshes keep the known source revision and report a stale preview.
TEST_F(native_assets_test, ShaderRefreshOnlyPublishesCompilableChanges)
{
    auto repository = open_asset_repository(root, workers, {});
    const assets::source_locator locator{"shader", "panel.hlsl"};
    const auto shader = create_material_shader(*repository, locator);
    const auto path = repository->locate(locator);
    const auto original = read_editor_source(path, workers, {});
    const auto initial = repository->snapshot();
    asset_panel panel{*repository, root};
    ASSERT_TRUE(panel.execute({control_kind::assets_select, assets::format_id(shader.id)}, nullptr,
                              workers, {}));
    const auto refresh = [&]
    {
        ASSERT_TRUE(panel.execute({control_kind::assets_refresh, {}}, nullptr, workers, {}));
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        while (repository->busy() && std::chrono::steady_clock::now() < deadline)
        {
            if (!panel.poll(nullptr, workers, {}))
            {
                std::this_thread::yield();
            }
        }

        ASSERT_FALSE(repository->busy()) << "Timed out refreshing shader";
    };

    write_editor_source(path, "invalid HLSL");
    ASSERT_NO_FATAL_FAILURE(refresh());
    EXPECT_EQ(assets::write_xml(repository->snapshot()), assets::write_xml(initial));

    panel_plan plan;
    panel.append_dock(plan, {0, 0, 720, 600});
    EXPECT_TRUE(std::ranges::any_of(plan.controls,
                                    [](const auto& item)
                                    {
                                        return item.label.starts_with("Shader refresh failed");
                                    }));
    write_editor_source(path, original + "\n// Accepted disk edit");
    ASSERT_NO_FATAL_FAILURE(refresh());
    const auto accepted = repository->snapshot().resolve(shader).revision;
    EXPECT_GT(accepted, initial.resolve(shader).revision);
    ASSERT_NO_FATAL_FAILURE(refresh());
    EXPECT_EQ(repository->snapshot().resolve(shader).revision, accepted);
}
} // namespace atlas::editor::tests
