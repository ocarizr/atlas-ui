/** @file @brief Native authoring, reference pixels and external source resolution for HLSL. */
#include "animation_panel.hpp"
#include "asset_panel.hpp"
#include "document_file.hpp"
#include "native_asset_test_support.hpp"
#include <atlas/mvvm_content/document.hpp>
#include <atlas/ui_renderer/paint_renderer.hpp>

namespace atlas::editor::tests
{
/// @brief Shared material assignments become per-image animation channels, not shared mutations.
TEST_F(native_assets_test, MaterialAssignedToImageExposesAndAnimatesInspectorSlot)
{
    auto repository = open_asset_repository(root, workers, {});
    const auto shader_result = create_material_shader(*repository, {"shader", "image.hlsl"});
    if (!shader_result)
    {
        FAIL() << "Expected shader result";
    }

    const auto& shader = *shader_result;
    ui_content::material_edit authored{.kind = ui::material_kind::shape, .shader = shader};
    authored.parameters.push_back({ui::property::material_union, 0.25F});
    const auto material_result =
        save_material_asset(*repository, {"material", "image.xml"}, authored, {});
    if (!material_result)
    {
        FAIL() << "Expected material result";
    }

    const auto& material = *material_result;
    auto mount = mount_editor_assets(*repository, root, workers, {});
    document_session session{new_document(), {*mount}, mount};
    ASSERT_TRUE(session.insert_element(element_type::visual, session.selected()));
    const auto element = std::string{session.selected()};
    session.assign_asset(material, mount);
    asset_panel panel{*repository, root};
    ASSERT_TRUE(panel.execute({control_kind::assets_select, assets::format_id(material.id)},
                              nullptr, workers, {}));
    panel_plan inspector;
    ASSERT_TRUE(panel.append_material_inspector(inspector, {0, 0, 340, 630}));
    EXPECT_TRUE(std::ranges::any_of(inspector.controls,
                                    [](const auto& control)
                                    {
                                        return control.label.starts_with("composition.x");
                                    }));

    animation_panel timeline;
    timeline.execute("new", session);
    timeline.execute("channels", session);
    panel_plan timeline_plan;
    timeline.append(timeline_plan, {0, 0, 1000, 1400}, session);
    const auto control = [&](ui::property field)
    {
        return std::ranges::find_if(timeline_plan.controls,
                                    [&](const auto& item)
                                    {
                                        return item.action.target ==
                                               "channel/" +
                                                   std::to_string(static_cast<unsigned>(field));
                                    });
    };
    const auto material_channel = control(ui::property::material_union);
    ASSERT_NE(material_channel, timeline_plan.controls.end());
    EXPECT_TRUE(material_channel->label.ends_with("Shader / composition.x"));
    EXPECT_EQ(control(ui::property::material_u_scale), timeline_plan.controls.end());
    timeline.execute(material_channel->action.target, session);
    session.select("root");
    panel_plan track_plan;
    timeline.append(track_plan, {0, 0, 1000, 1400}, session);
    EXPECT_TRUE(std::ranges::any_of(track_plan.controls,
                                    [](const auto& item)
                                    {
                                        return item.action.target == "track/0" &&
                                               item.label.ends_with(" / composition.x");
                                    }));
    const auto clip_id = session.document().animations.front().id;
    using namespace std::chrono_literals;
    session.edit_animations(
        [](auto& clips)
        {
            auto& clip = clips.front().clip;
            clip.duration = 100ms;
            clip.tracks.front().keys.push_back({100ms, 0.75F});
        });
    session.seek_animation_preview(clip_id, 50ms);
    EXPECT_FLOAT_EQ(session.animation_value(element, ui::property::material_union), 0.5F);
    session.clear_animation_preview();
    EXPECT_FLOAT_EQ(session.animation_value(element, ui::property::material_union), 0.25F);
}

/// @brief Sampled materials expose UV channels and supply the assigned image to the preview.
TEST_F(native_assets_test, SampledMaterialBindsImageAndAnimatesUvScale)
{
    auto repository = open_asset_repository(root, workers, {});
    const auto encoded = files.path().parent_path() / "one_pixel.bmp";
    constexpr std::array<std::uint8_t, 58> bitmap{
        0x42, 0x4D, 58, 0, 0, 0, 0, 0, 0,  0, 54, 0, 0, 0, 40, 0,  0,   0, 1, 0,
        0,    0,    1,  0, 0, 0, 1, 0, 24, 0, 0,  0, 0, 0, 4,  0,  0,   0, 0, 0,
        0,    0,    0,  0, 0, 0, 0, 0, 0,  0, 0,  0, 0, 0, 32, 64, 192, 0};
    write_editor_source(encoded, {reinterpret_cast<const char*>(bitmap.data()), bitmap.size()});
    repository->begin({encoded, {"texture", "one_pixel.bmp"}, assets::asset_type::texture});
    ASSERT_TRUE(finish(*repository));
    const auto texture = repository->snapshot().document().records.front().reference;
    const ui_content::material_edit authored{.texture = texture};
    const auto material_result =
        save_material_asset(*repository, {"material", "sampled.xml"}, authored, {});
    if (!material_result)
    {
        FAIL() << "Expected material result";
    }

    const auto& material = *material_result;
    auto mount = mount_editor_assets(*repository, root, workers, {});
    document_session session{new_document(), {*mount}, mount};
    ASSERT_TRUE(session.insert_element(element_type::visual, session.selected()));
    const auto element = std::string{session.selected()};
    session.assign_asset(material, mount);

    asset_panel panel{*repository, root};
    ASSERT_TRUE(panel.execute({control_kind::assets_select, assets::format_id(material.id)},
                              nullptr, workers, {}));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    const auto preview = [&]
    {
        panel_plan plan;
        panel.append_document_images(plan, session);
        (void)panel.append_material_inspector(plan, {0, 0, 340, 630});
        return plan;
    };
    auto frame = preview();
    while ((!frame.inspector_pixels || frame.document_images.empty()) &&
           std::chrono::steady_clock::now() < deadline)
    {
        const bool inspector_changed = panel.poll(nullptr, workers, {});
        const bool document_changed = panel.poll_document_images(session, workers, {});
        if (inspector_changed || document_changed)
        {
            frame = preview();
        }

        std::this_thread::yield();
    }

    ASSERT_TRUE(frame.inspector_pixels) << "Inspector image decode did not publish";
    ASSERT_EQ(frame.document_images.size(), 1U) << "Document image decode did not publish";
    EXPECT_EQ(frame.document_images.front().element, session.preview_element(element));
    EXPECT_EQ(frame.inspector_pixels->pixels.at(0), std::byte{192});
    using namespace std::chrono_literals;
    session.edit_animations(
        [&](auto& clips)
        {
            clips.push_back(
                {.id = "uv",
                 .clip = {
                     100ms,
                     {{element, ui::property::material_u_scale, {{0ms, 1.F}, {100ms, 2.F}}}}}});
        });
    session.seek_animation_preview("uv", 50ms);
    EXPECT_FLOAT_EQ(session.animation_value(element, ui::property::material_u_scale), 1.5F);
}

/// @brief New shared assets start without overrides and Inspector edits support reset and undo.
TEST_F(native_assets_test, CreatesAndEditsSharedMaterialThroughContentBrowser)
{
    auto repository = open_asset_repository(root, workers, {});
    const auto shader_result = create_material_shader(*repository, {"shader", "panel.hlsl"});
    if (!shader_result)
    {
        FAIL() << "Expected shader result";
    }

    const auto& shader = *shader_result;
    asset_panel panel{*repository, root};
    const auto run = [&](control_kind kind, std::string target)
    {
        ASSERT_TRUE(panel.execute({kind, std::move(target)}, nullptr, workers, {}));
    };
    panel_plan initial;
    panel.append_dock(initial, {0, 0, 720, 600});
    run(control_kind::assets_content, "folder:material");
    run(control_kind::assets_content, "create-material");
    panel_plan compact;
    panel.append_dock(compact, {0, 0, 465, 100});
    ASSERT_TRUE(panel.append_material_inspector(compact, {470, 0, 220, 210}));
    EXPECT_TRUE(std::ranges::any_of(compact.controls,
                                    [](const auto& control)
                                    {
                                        return control.enabled && control.label == "panel.hlsl";
                                    }));
    for (const unsigned char letter : std::string_view{"panel"})
    {
        const input::event event{.kind = input::event_kind::text_input, .control = letter};
        ASSERT_TRUE(panel.search_input({&event, 1}, "material-name"));
    }

    run(control_kind::assets_content, "material/create");
    ASSERT_EQ(repository->snapshot().document().records.size(), 1U);
    run(control_kind::assets_content, "material/pick/" + assets::format_id(shader.id));
    run(control_kind::assets_content, "material/create");
    ASSERT_EQ(repository->snapshot().document().records.size(), 2U);
    const auto rows = repository->browse(assets::asset_type::material);
    ASSERT_EQ(rows.size(), 1U);
    const auto ref = rows.front().record.reference;
    const auto load = [&]
    {
        const auto material = repository->browse(assets::asset_type::material).front().record;
        return ui_content::parse_material_edit_xml(
            {read_registered_source(*repository, material, workers, {})});
    };
    const auto initial_values = load();
    if (!initial_values)
    {
        FAIL() << "Expected a readable material edit";
    }

    EXPECT_TRUE(initial_values->parameters.empty());

    run(control_kind::assets_content,
        "material/field/" + std::to_string(static_cast<unsigned>(ui::property::material_alpha)));
    for (const unsigned char letter : std::string_view{"0.5"})
    {
        const input::event event{.kind = input::event_kind::text_input, .control = letter};
        ASSERT_TRUE(panel.search_input({&event, 1}, "material-scalar"));
    }

    run(control_kind::assets_content, "material/apply-value");
    run(control_kind::assets_content, "material/save");
    const auto changed_result = load();
    if (!changed_result)
    {
        FAIL() << "Expected changed result";
    }

    const auto& changed = *changed_result;
    ASSERT_EQ(changed.parameters.size(), 1U);
    EXPECT_FLOAT_EQ(changed.parameters.front().value, 0.5F);
    run(control_kind::assets_content, "material/undo");
    run(control_kind::assets_content, "material/save");
    const auto restored_values = load();
    if (!restored_values)
    {
        FAIL() << "Expected a readable material edit";
    }

    EXPECT_TRUE(restored_values->parameters.empty());
    EXPECT_GT(repository->snapshot().resolve(ref).revision, 1U);
}

/// @brief Replacement requires confirmation and retains only compatible authored assignments.
TEST_F(native_assets_test, MigratesMaterialAssignmentsOnlyAfterShaderConfirmation)
{
    auto repository = open_asset_repository(root, workers, {});
    const auto shape_result = create_material_shader(*repository, {"shader", "shape.hlsl"});
    if (!shape_result)
    {
        FAIL() << "Expected shape result";
    }

    const auto& shape = *shape_result;
    const auto sampled_path = files.path().parent_path() / "sampled.hlsl";
    write_editor_source(sampled_path, R"(
cbuffer material : register(b1) { float4 uv_transform; };
Texture2D<float4> image : register(t0);
SamplerState sampling : register(s0);
float4 atlas_material(float4 color, float2 uv)
{
    return image.Sample(sampling, uv * uv_transform.zw + uv_transform.xy) * color;
}
)");
    repository->begin({sampled_path, {"shader", "sampled.hlsl"}, assets::asset_type::shader});
    ASSERT_TRUE(finish(*repository));
    const auto sampled =
        repository->browse(assets::asset_type::shader, "sampled").front().record.reference;
    ui_content::material_edit initial{.kind = ui::material_kind::shape, .shader = shape};
    initial.parameters = {{ui::property::material_union, 0.25F},
                          {ui::property::material_red, 0.5F}};
    const auto asset_result =
        save_material_asset(*repository, {"material", "replace.xml"}, initial, {});
    if (!asset_result)
    {
        FAIL() << "Expected asset result";
    }

    const auto& asset = *asset_result;
    asset_panel panel{*repository, root};
    ASSERT_TRUE(panel.execute({control_kind::assets_select, assets::format_id(asset.id)}, nullptr,
                              workers, {}));
    const auto command = [&](std::string target)
    {
        ASSERT_TRUE(
            panel.execute({control_kind::assets_content, std::move(target)}, nullptr, workers, {}));
    };
    const auto load = [&]
    {
        const auto material = repository->browse(assets::asset_type::material).front().record;
        return ui_content::parse_material_edit_xml(
            {read_registered_source(*repository, material, workers, {})});
    };

    command("material/shader");
    command("material/pick/" + assets::format_id(sampled.id));
    const auto before_replace = load();
    if (!before_replace)
    {
        FAIL() << "Expected a readable material edit";
    }

    EXPECT_EQ(before_replace->shader, shape);
    command("material/replace");
    command("material/save");
    const auto draft_result = load();
    if (!draft_result)
    {
        FAIL() << "Expected draft result";
    }

    const auto& draft = *draft_result;
    EXPECT_EQ(draft.shader, sampled);
    EXPECT_FALSE(draft.texture);
    ASSERT_EQ(draft.parameters.size(), 1U);
    EXPECT_EQ(draft.parameters.front().slot, ui::property::material_red);
    EXPECT_FLOAT_EQ(draft.parameters.front().value, 0.5F);
    command("material/undo");
    command("material/save");
    const auto restored_edit = load();
    if (!restored_edit)
    {
        FAIL() << "Expected a readable material edit";
    }

    EXPECT_EQ(restored_edit->shader, shape);
    EXPECT_EQ(restored_edit->parameters.size(), 2U);
}

/// @brief The created Lua table attaches to the widget while a visual child remains selected.
TEST_F(native_assets_test, CreatesWidgetOwnedLuaSourceWithVisualChildSelected)
{
    auto repository = open_asset_repository(root, workers, {});
    const auto xml = mvvm_content::try_write_xml(
        {"hud", {{"label", std::string{"Initial"}}}, {}, {{"changed"}}});
    ASSERT_NE(xml.value_if(), nullptr);
    const auto model = save_view_model_asset(*repository, "hud.xml", *xml.value_if(), {});
    auto mount = mount_editor_assets(*repository, root, workers, {});
    document_session widget{new_document(), {*mount}, mount};
    ASSERT_TRUE(widget.attach_model({"hud", *model}, mount));
    ASSERT_TRUE(widget.insert_element(element_type::visual, widget.selected()));
    const auto child = std::string{widget.selected()};
    asset_panel panel{*repository, root};
    const auto path = panel.widget_script_destination("hud");
    EXPECT_EQ(path, "widgets/hud.lua");
    EXPECT_EQ(repository->browse(assets::asset_type::script).size(), 0U);

    EXPECT_FALSE(panel.create_widget_script(widget, path, "missing", workers, {}));
    ASSERT_TRUE(panel.create_widget_script(widget, path, "hud", workers, {}));
    const auto& behavior = widget.document().script;
    if (!behavior)
    {
        FAIL() << "The widget did not retain its Lua behavior";
        return;
    }

    EXPECT_EQ(behavior->script.model, "hud");
    EXPECT_EQ(widget.selected(), child);
    const auto scripts = repository->browse(assets::asset_type::script);
    ASSERT_EQ(scripts.size(), 1U);
    EXPECT_EQ(behavior->script.source, scripts.front().record.reference);
    EXPECT_TRUE(read_registered_source(*repository, scripts.front().record, workers, {})
                    .ends_with("return {}\n"));
}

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
    const auto parameters =
        ui_renderer::reflect_material_parameters({1, ui::material_kind::shape, source});
    ASSERT_NE(parameters.value_if(), nullptr);
    EXPECT_FALSE(parameters.value_if()->empty());

    ASSERT_NO_FATAL_FAILURE(click("+"));
    ASSERT_NO_FATAL_FAILURE(click("Create shader"));
    name("button_glow");
    ASSERT_NO_FATAL_FAILURE(click("Create"));
    EXPECT_EQ(assets::write_xml(repository->snapshot()), assets::write_xml(created));
    EXPECT_EQ(read_editor_source(destination, workers, {}), source);

    renderer::device graphics{{renderer::adapter_preference::software}};
    renderer::resource_store resources{graphics};
    renderer::pass_renderer passes{resources};
    auto rendering = ui_renderer::paint_renderer::create(resources, passes);
    ASSERT_NE(rendering.value_if(), nullptr);
    auto& painter = **rendering.value_if();
    const auto target_result =
        resources.try_create_texture({16, 16, renderer::texture_role::color_target});
    ASSERT_TRUE(target_result.has_value());
    const auto target = *target_result.value_if();
    ui::paint_quad quad;
    quad.bounds = quad.clip = {0, 0, 16, 16};
    constexpr std::array<ui::layout_point, 6> uv{{{0, 0}, {1, 0}, {0, 1}, {0, 1}, {1, 0}, {1, 1}}};
    for (std::size_t i = 0; i < uv.size(); ++i)
    {
        quad.vertices.at(i) = {{uv.at(i).x * 16, uv.at(i).y * 16}, uv.at(i), {1, 1, 1, 1}};
    }

    ASSERT_TRUE(painter.register_shader({1, ui::material_kind::shape, source}).has_value());
    quad.material = ui::material_style{.kind = ui::material_kind::shape, .shader = 1};
    const auto submitted =
        painter.submit_quads({quad.bounds, std::span{&quad, 1}}, target, {16, 16});
    ASSERT_NE(submitted.value_if(), nullptr);
    ASSERT_TRUE(resources.try_wait(*submitted.value_if()).has_value());
    const auto pixels_result = resources.try_readback(target);
    ASSERT_TRUE(pixels_result.has_value());
    const auto& pixels = *pixels_result.value_if();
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
    const auto workspace = project_root / "project.code-workspace";
    write_editor_source(descriptor, "version: 1\n");
    write_editor_source(workspace, "{\"folders\":[{\"path\":\".\"}]}");
    const auto project_result = application::load_project_descriptor(descriptor);
    if (!project_result)
    {
        FAIL() << "Expected project result";
    }

    const auto& project = *project_result;
    auto repository = open_asset_repository(project, workers, {});
    const auto shader_result = create_material_shader(*repository, {"shader", "old.hlsl"});
    if (!shader_result)
    {
        FAIL() << "Expected shader result";
    }

    const auto& shader = *shader_result;
    ASSERT_TRUE(project.source_root("shader"));
    const auto previous = *project.source_root("shader") / "old.hlsl";
    repository->begin({previous, {"shader", "moved.hlsl"}, shader.type, shader});
    ASSERT_TRUE(finish(*repository));

    ASSERT_TRUE(project.source_root("shader"));
    const auto moved = *project.source_root("shader") / "moved.hlsl";
    std::vector<std::filesystem::path> arguments;
    // Windows can expand an 8.3 alias when resolving the project directory.
    const auto expect_code_arguments = [&]
    {
        ASSERT_EQ(arguments.size(), 2U);
        EXPECT_TRUE(std::filesystem::equivalent(arguments.at(0), workspace));
        EXPECT_TRUE(std::filesystem::equivalent(arguments.at(1), moved));
    };
    asset_panel panel{*repository, project_root, [&](std::span<const std::filesystem::path> paths)
                      {
                          arguments.assign(paths.begin(), paths.end());
                          return true;
                      }};
    ASSERT_TRUE(panel.execute({control_kind::assets_open, assets::format_id(shader.id)}, nullptr,
                              workers, {}));
    ASSERT_NO_FATAL_FAILURE(expect_code_arguments());
    arguments.clear();
    const control_action click{control_kind::assets_shader_select, assets::format_id(shader.id)};
    ASSERT_TRUE(panel.execute(click, nullptr, workers, {}));
    EXPECT_TRUE(arguments.empty());
    ASSERT_TRUE(panel.execute(click, nullptr, workers, {}));
    ASSERT_NO_FATAL_FAILURE(expect_code_arguments());
    arguments.clear();
    ASSERT_TRUE(std::filesystem::remove(moved));
    EXPECT_FALSE(panel.execute({control_kind::assets_open, assets::format_id(shader.id)}, nullptr,
                               workers, {}));
    EXPECT_TRUE(arguments.empty());
}

/// @brief Rejected HLSL refreshes keep the known source revision and report a stale preview.
TEST_F(native_assets_test, ShaderRefreshOnlyPublishesCompilableChanges)
{
    auto repository = open_asset_repository(root, workers, {});
    const assets::source_locator locator{"shader", "panel.hlsl"};
    const auto shader_result = create_material_shader(*repository, locator);
    if (!shader_result)
    {
        FAIL() << "Expected shader result";
    }

    const auto& shader = *shader_result;
    const auto material_result =
        save_material_asset(*repository, {"material", "panel.xml"},
                            {.kind = ui::material_kind::shape, .shader = shader}, {});
    if (!material_result)
    {
        FAIL() << "Expected material result";
    }

    const auto& material = *material_result;
    const auto path = repository->locate(locator);
    const auto original = read_editor_source(path, workers, {});
    const auto initial = repository->snapshot();
    asset_panel panel{*repository, root};
    ASSERT_TRUE(panel.execute({control_kind::assets_select, assets::format_id(material.id)},
                              nullptr, workers, {}));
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
    ASSERT_TRUE(panel.execute({control_kind::assets_select, assets::format_id(material.id)},
                              nullptr, workers, {}));
    panel_plan inspector;
    ASSERT_TRUE(panel.append_material_inspector(inspector, {0, 0, 340, 630}));
    EXPECT_FALSE(inspector.inspector_preview.empty());
    EXPECT_TRUE(std::ranges::any_of(inspector.controls,
                                    [](const auto& item)
                                    {
                                        return item.label.starts_with("Preview stale.");
                                    }));
    ASSERT_TRUE(panel.execute({control_kind::assets_select, assets::format_id(shader.id)}, nullptr,
                              workers, {}));
    write_editor_source(path, original + "\n// Accepted disk edit");
    ASSERT_NO_FATAL_FAILURE(refresh());
    const auto accepted = repository->snapshot().resolve(shader).revision;
    EXPECT_GT(accepted, initial.resolve(shader).revision);
    ASSERT_NO_FATAL_FAILURE(refresh());
    EXPECT_EQ(repository->snapshot().resolve(shader).revision, accepted);
}
} // namespace atlas::editor::tests
