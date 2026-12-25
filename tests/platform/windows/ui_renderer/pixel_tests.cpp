/** @file @brief Software D3D12 validates ordered UI pixels, clips, textures and retirement. */
#include <atlas/jobs/job_system.hpp>
#include <atlas/ui/element_tree.hpp>
#include <atlas/ui_renderer/paint_renderer.hpp>
#include <chrono>
#include <gtest/gtest.h>

namespace atlas::ui_renderer::tests
{
class pixel_test : public ::testing::Test
{
  protected:
    pixel_test() = default; ///< Ordinary reference tests run without a profiling sink.

    explicit pixel_test(std::shared_ptr<diagnostics::profiler> capture)
        : graphics{{renderer::adapter_preference::software}, {}, {{}, std::move(capture)}}
    {
    } ///< Enable native timestamps for the material profiling probe.

    void TearDown() override
    {
        ASSERT_TRUE(graphics.try_wait_idle().has_value());
        const auto errors = graphics.try_debug_error_count();
        ASSERT_TRUE(errors.has_value());
        EXPECT_EQ(*errors.value_if(), 0u);
    } ///< Drain every frame before checking native validation.

    renderer::device graphics{{renderer::adapter_preference::software}}; ///< WARP reference.
    renderer::resource_store resources{graphics}; ///< Fence-retained resources.
    renderer::pass_renderer passes{resources};    ///< Generic ordered pass submission.

    /// @brief Publish the adapter only after both default pipelines are admitted.
    void SetUp() override
    {
        auto created = paint_renderer::create(resources, passes);
        ASSERT_NE(created.value_if(), nullptr);
        renderer = std::move(*created.value_if());
    }

    /// @brief Only a complete submission may produce a GPU wait.
    bool wait(const paint_result<renderer::completion_token>& submitted)
    {
        return submitted.has_value() && resources.try_wait(*submitted.value_if()).has_value();
    }

    /// @brief Read the most recent upload size or batch count on the owner.
    static std::size_t count_of(const paint_result<std::size_t>& count)
    {
        EXPECT_NE(count.value_if(), nullptr);
        return count.has_value() ? *count.value_if() : 0;
    }

    std::unique_ptr<paint_renderer> renderer;       ///< Platform-neutral UI adapter.
    jobs::job_system workers{2};                    ///< Shared CPU pool.
    ui::element_tree tree;                          ///< Owner-local test content.
    ui::layout_engine layout{workers.dispatcher()}; ///< Geometry source.
    ui::paint_engine paint{workers.dispatcher()};   ///< Immutable paint packets.
}; ///< RAII releases services after their users.

/// @brief Keep timing capture local to the material probe.
class material_pixel_test : public pixel_test
{
  protected:
    material_pixel_test() : pixel_test{std::make_shared<diagnostics::profiler>()}
    {
    } ///< Keep the capture alive through the device's services.
};

/// @brief Reference pixels isolate corner treatment, morph and GPU glow phase.
TEST_F(material_pixel_test, MaterialShapeChangesPixelsWithoutChangingGeometry)
{
    const auto node = tree.create();
    ui::paint_style style;
    style.fill = true;
    style.color = {1, 0, 0, 1};
    style.material = ui::material_style{.kind = ui::material_kind::shape};
    tree.set_paint(node, style);
    const auto geometry = layout.update(tree, {0, 0, 64, 64});
    const auto target_result =
        resources.try_create_texture({64, 64, renderer::texture_role::color_target});
    ASSERT_TRUE(target_result.has_value());
    const auto target = *target_result.value_if();
    const auto render = [&](const ui::material_style& value)
    {
        tree.set_material(node, value);
        const auto packet = paint.calculate(tree.snapshot(), geometry);
        EXPECT_EQ(packet.revision(), geometry.revision());
        EXPECT_TRUE(wait(renderer->submit(packet, target, {64, 64})));
        EXPECT_EQ(count_of(renderer->last_vertex_bytes()), 6 * sizeof(renderer::vertex));
        EXPECT_EQ(count_of(renderer->last_draws()), 1U);
        return resources.try_readback(target);
    };
    const auto red = [](const auto& pixels, std::size_t x, std::size_t y)
    {
        return std::to_integer<unsigned>(pixels[(y * 64 + x) * 4]);
    };
    ui::material_style shape{.kind = ui::material_kind::shape};
    auto rectangle_result = render(shape);
    ASSERT_TRUE(rectangle_result.has_value());
    const auto& rectangle = *rectangle_result.value_if();
    EXPECT_EQ(red(rectangle, 32, 32), 255U);
    EXPECT_GT(red(rectangle, 11, 11), 220U);
    shape.radius[0] = 1;
    shape.bevel = 1;
    auto cut_corner_result = render(shape);
    ASSERT_TRUE(cut_corner_result.has_value());
    const auto& cut_corner = *cut_corner_result.value_if();
    EXPECT_LT(red(cut_corner, 11, 11), 32U);
    EXPECT_GT(red(cut_corner, 52, 11), 220U);
    shape.morph = 1;
    auto circle_result = render(shape);
    ASSERT_TRUE(circle_result.has_value());
    const auto& circle = *circle_result.value_if();
    EXPECT_LT(red(circle, 52, 11), 32U);
    shape.glow = 1;
    auto bright_result = render(shape);
    ASSERT_TRUE(bright_result.has_value());
    const auto& bright = *bright_result.value_if();
    const auto cached = paint.calculate(tree.snapshot(), geometry);
    const auto start = std::chrono::steady_clock::now();
    const auto done =
        renderer->submit_quads({cached.viewport(), cached.quads(), 0.5f}, target, {64, 64});
    const auto cpu_time =
        std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
    ASSERT_TRUE(wait(done));
    ASSERT_TRUE(passes.try_collect().has_value());
    const auto dim_result = resources.try_readback(target);
    ASSERT_TRUE(dim_result.has_value());
    const auto& dim = *dim_result.value_if();
    EXPECT_GT(red(bright, 59, 32), red(dim, 59, 32));
    const auto timing = passes.try_gpu_timing();
    ASSERT_TRUE(timing.has_value());
    EXPECT_GE(timing.value_if()->last_duration_us, 0);
    const auto timing_2 = passes.try_gpu_timing();
    ASSERT_TRUE(timing_2.has_value());
    EXPECT_EQ(timing_2.value_if()->completed_frames > 0, diagnostics::instrumentation_enabled);
    RecordProperty("cached_phase_submit_us", std::to_string(cpu_time));
    const auto timing_3 = passes.try_gpu_timing();
    ASSERT_TRUE(timing_3.has_value());
    RecordProperty("cached_phase_gpu_us", std::to_string(timing_3.value_if()->last_duration_us));
    RecordProperty("cached_phase_vertex_bytes",
                   static_cast<int>(count_of(renderer->last_vertex_bytes())));
    RecordProperty("cached_phase_draws", static_cast<int>(count_of(renderer->last_draws())));
}

/// @brief A textured material modulates sampled pixels and rejects a retired descriptor.
TEST_F(pixel_test, TextureMaterialsTintAndBatchWithoutWeakeningResidency)
{
    ui::paint_style style;
    style.fill = true;
    style.texture = 5;
    style.material = ui::material_style{.tint = {0, 1, 0, 1}};
    tree.set_paint(tree.create(), style);
    tree.set_paint(tree.create(), style);
    const auto geometry = layout.update(tree, {0, 0, 16, 16});
    const auto packet = paint.calculate(tree.snapshot(), geometry);
    const auto image_result = resources.try_create_texture({1, 1});
    ASSERT_TRUE(image_result.has_value());
    const auto image = *image_result.value_if();
    const std::array white{std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}};
    ASSERT_TRUE(resources.try_upload(image, white).has_value());
    const auto view_result = resources.try_create_view(image);
    ASSERT_TRUE(view_result.has_value());
    const auto view = *view_result.value_if();
    const std::array bindings{texture_binding{5, view}};
    const auto target_result =
        resources.try_create_texture({16, 16, renderer::texture_role::color_target});
    ASSERT_TRUE(target_result.has_value());
    const auto target = *target_result.value_if();
    EXPECT_TRUE(wait(renderer->submit(packet, target, {16, 16}, bindings)));
    const auto pixels_result = resources.try_readback(target);
    ASSERT_TRUE(pixels_result.has_value());
    const auto& pixels = *pixels_result.value_if();
    EXPECT_EQ(std::to_integer<unsigned>(pixels[0]), 0U);
    EXPECT_EQ(std::to_integer<unsigned>(pixels[1]), 255U);
    EXPECT_EQ(count_of(renderer->last_draws()), 1U);
    EXPECT_EQ(count_of(renderer->last_vertex_bytes()), 12 * sizeof(renderer::vertex));
    ASSERT_TRUE(resources.try_release(view).has_value());
    const auto stale = renderer->submit(packet, target, {16, 16}, bindings);
    ASSERT_NE(stale.error_if(), nullptr);
    EXPECT_EQ(*stale.error_if(), paint_errc::submission);
}

/// @brief Verify foreground and clip produce reference pixels and retire geometry.
TEST_F(pixel_test, ForegroundAndClipProduceReferencePixelsAndRetireGeometry)
{
    const auto background = tree.create();
    ui::paint_style red;
    red.fill = true;
    red.color = {1, 0, 0, 1};
    red.layer = 10;
    tree.set_paint(background, red);
    const auto front = tree.create();
    ui::layout_style size;
    size.intrinsic = {8, 8};
    size.horizontal = ui::layout_alignment::start;
    size.vertical = ui::layout_alignment::start;
    tree.set_layout(front, size);
    auto green = red;
    green.layer = 0;
    green.color = {0, 1, 0, 1};
    green.clip = true;
    tree.set_paint(front, green);
    tree.set_viewport({0, 0, 16, 16});
    const auto input = tree.snapshot();
    const auto packet = paint.calculate(input, layout.calculate(input));
    const auto target_result =
        resources.try_create_texture({16, 16, renderer::texture_role::color_target});
    ASSERT_TRUE(target_result.has_value());
    const auto target = *target_result.value_if();
    const auto done = renderer->submit(packet, target, {16, 16});
    ASSERT_TRUE(wait(done));
    const auto pixels_result = resources.try_readback(target);
    ASSERT_TRUE(pixels_result.has_value());
    const auto& pixels = *pixels_result.value_if();
    EXPECT_EQ(std::to_integer<unsigned>(pixels[0]), 0u);
    EXPECT_EQ(std::to_integer<unsigned>(pixels[1]), 255u);
    const auto far = (12u * 16u + 12u) * 4u;
    EXPECT_EQ(std::to_integer<unsigned>(pixels[far]), 255u);
    EXPECT_EQ(std::to_integer<unsigned>(pixels[far + 1]), 0u);
    ASSERT_TRUE(resources.try_collect().has_value());
    const auto occupancy = resources.try_statistics();
    ASSERT_TRUE(occupancy.has_value());
    EXPECT_EQ(occupancy.value_if()->retired_resources, 0u);
}

/// @brief Verify resident texture clips oversized child and survives handle retirement.
TEST_F(pixel_test, ResidentTextureClipsOversizedChildAndSurvivesHandleRetirement)
{
    const auto root = tree.create();
    ui::layout_style fixed;
    fixed.constraints.minimum = {8, 8};
    fixed.constraints.maximum = {8, 8};
    fixed.horizontal = ui::layout_alignment::start;
    fixed.vertical = ui::layout_alignment::start;
    tree.set_layout(root, fixed);
    ui::paint_style clip;
    clip.clip = true;
    tree.set_paint(root, clip);
    const auto child = tree.create(root);
    fixed.constraints.minimum = {16, 16};
    fixed.constraints.maximum = {16, 16};
    tree.set_layout(child, fixed);
    clip.fill = true;
    clip.clip = false;
    clip.texture = 7;
    tree.set_paint(child, clip);
    tree.set_viewport({0, 0, 16, 16});
    const auto input = tree.snapshot();
    const auto packet = paint.calculate(input, layout.calculate(input));
    const auto image_result = resources.try_create_texture({1, 1});
    ASSERT_TRUE(image_result.has_value());
    const auto image = *image_result.value_if();
    const std::array<std::byte, 4> blue{std::byte{0}, std::byte{0}, std::byte{255}, std::byte{255}};
    ASSERT_TRUE(resources.try_upload(image, blue).has_value());
    const auto view_result = resources.try_create_view(image);
    ASSERT_TRUE(view_result.has_value());
    const auto view = *view_result.value_if();
    const auto target_result =
        resources.try_create_texture({16, 16, renderer::texture_role::color_target});
    ASSERT_TRUE(target_result.has_value());
    const auto target = *target_result.value_if();
    const std::array bindings{texture_binding{7, view}};
    const auto done = renderer->submit(packet, target, {16, 16}, bindings);
    ASSERT_TRUE(resources.try_release(view).has_value());
    ASSERT_TRUE(resources.try_release(image).has_value());
    ASSERT_TRUE(wait(done));
    const auto pixels_result = resources.try_readback(target);
    ASSERT_TRUE(pixels_result.has_value());
    const auto& pixels = *pixels_result.value_if();
    EXPECT_EQ(std::to_integer<unsigned>(pixels[2]), 255u);
    const auto outside = (12u * 16u + 12u) * 4u;
    EXPECT_NE(std::to_integer<unsigned>(pixels[outside + 2]), 255u);
    ASSERT_TRUE(resources.try_collect().has_value());
    const auto occupancy_2 = resources.try_statistics();
    ASSERT_TRUE(occupancy_2.has_value());
    EXPECT_EQ(occupancy_2.value_if()->retired_descriptors, 0u);
    const auto occupancy_3 = resources.try_statistics();
    ASSERT_TRUE(occupancy_3.has_value());
    EXPECT_EQ(occupancy_3.value_if()->retired_resources, 0u);
}

/// @brief Verify missing texture and duplicate keys reject before gpu allocation or target write.
TEST_F(pixel_test, MissingTextureAndDuplicateKeysRejectBeforeGpuAllocationOrTargetWrite)
{
    const auto node = tree.create();
    ui::paint_style style;
    style.fill = true;
    style.texture = 7;
    tree.set_paint(node, style);
    tree.set_viewport({0, 0, 16, 16});
    const auto source = tree.snapshot();
    const auto packet = paint.calculate(source, layout.calculate(source));
    const auto target_result =
        resources.try_create_texture({16, 16, renderer::texture_role::color_target});
    ASSERT_TRUE(target_result.has_value());
    const auto target = *target_result.value_if();
    renderer::pass_description initial;
    initial.color.target = target;
    initial.color.clear_color = {0.2f, 0.4f, 0.6f, 1};
    const std::array initial_passes{initial};
    const auto initial_frame = renderer::frame_plan::try_create(initial_passes);
    ASSERT_NE(initial_frame.value_if(), nullptr);
    const auto initial_submission = passes.try_submit(*initial_frame.value_if());
    ASSERT_NE(initial_submission.value_if(), nullptr);
    ASSERT_TRUE(resources.try_wait(*initial_submission.value_if()).has_value());
    const auto before_pixels_result = resources.try_readback(target);
    ASSERT_TRUE(before_pixels_result.has_value());
    const auto& before_pixels = *before_pixels_result.value_if();
    const auto before_result = resources.try_statistics();
    ASSERT_TRUE(before_result.has_value());
    const auto before = *before_result.value_if();
    const auto missing = renderer->submit(packet, target, {16, 16});
    ASSERT_NE(missing.error_if(), nullptr);
    EXPECT_EQ(*missing.error_if(), paint_errc::binding);
    const auto occupancy_4 = resources.try_statistics();
    ASSERT_TRUE(occupancy_4.has_value());
    EXPECT_EQ(occupancy_4.value_if()->live_resources, before.live_resources);
    const auto occupancy_5 = resources.try_statistics();
    ASSERT_TRUE(occupancy_5.has_value());
    EXPECT_EQ(occupancy_5.value_if()->pending_transfers, before.pending_transfers);
    const auto view_result = resources.try_create_view(target);
    ASSERT_TRUE(view_result.has_value());
    const auto view = *view_result.value_if();
    const std::array duplicate{texture_binding{7, view}, texture_binding{7, view}};
    const auto invalid = renderer->submit(packet, target, {16, 16}, duplicate);
    ASSERT_NE(invalid.error_if(), nullptr);
    EXPECT_EQ(*invalid.error_if(), paint_errc::binding);
    EXPECT_EQ(count_of(renderer->last_draws()), 0);
    const auto readback = resources.try_readback(target);
    ASSERT_TRUE(readback.has_value());
    EXPECT_EQ(*readback.value_if(), before_pixels);
    ASSERT_TRUE(resources.try_release(view).has_value());
}

/// @brief Verify adjacent compatible quads batch without reordering alpha.
TEST_F(pixel_test, AdjacentCompatibleQuadsBatchWithoutReorderingAlpha)
{
    const auto back = tree.create();
    const auto front = tree.create();
    ui::paint_style style;
    style.fill = true;
    style.color = {1, 0, 0, 1};
    tree.set_paint(back, style);
    style.color = {0, 1, 0, 0.5f};
    tree.set_paint(front, style);
    tree.set_viewport({0, 0, 16, 16});
    const auto source = tree.snapshot();
    const auto packet = paint.calculate(source, layout.calculate(source));
    const auto target_result =
        resources.try_create_texture({16, 16, renderer::texture_role::color_target});
    ASSERT_TRUE(target_result.has_value());
    const auto target = *target_result.value_if();
    EXPECT_TRUE(wait(renderer->submit(packet, target, {16, 16})));
    EXPECT_EQ(count_of(renderer->last_draws()), 1);
    const auto pixels_result = resources.try_readback(target);
    ASSERT_TRUE(pixels_result.has_value());
    const auto& pixels = *pixels_result.value_if();
    EXPECT_NEAR(std::to_integer<unsigned>(pixels[0]), 128, 1);
    EXPECT_NEAR(std::to_integer<unsigned>(pixels[1]), 128, 1);
    EXPECT_EQ(std::to_integer<unsigned>(pixels[2]), 0);
}

/// @brief Logical viewport origins and pixel scaling preserve a fixed nested mask.
TEST_F(pixel_test, OffsetLogicalViewportScalesClipToPhysicalAttachment)
{
    const auto root = tree.create();
    ui::layout_style size;
    size.constraints.minimum = {8, 8};
    size.constraints.maximum = {8, 8};
    size.horizontal = ui::layout_alignment::start;
    size.vertical = ui::layout_alignment::start;
    tree.set_layout(root, size);
    ui::paint_style style;
    style.clip = true;
    tree.set_paint(root, style);
    const auto child = tree.create(root);
    style.fill = true;
    style.clip = false;
    style.color = {1, 1, 1, 1};
    tree.set_paint(child, style);
    size.constraints.minimum = {16, 16};
    size.constraints.maximum = {16, 16};
    tree.set_layout(child, size);
    tree.set_viewport({100, 50, 16, 16});
    const auto source = tree.snapshot();
    const auto packet = paint.calculate(source, layout.calculate(source));
    const auto target_result =
        resources.try_create_texture({32, 32, renderer::texture_role::color_target});
    ASSERT_TRUE(target_result.has_value());
    const auto target = *target_result.value_if();
    EXPECT_TRUE(wait(renderer->submit(packet, target, {32, 32})));
    const auto pixels_result = resources.try_readback(target);
    ASSERT_TRUE(pixels_result.has_value());
    const auto& pixels = *pixels_result.value_if();
    const auto inside = (15u * 32u + 15u) * 4u;
    const auto outside = (16u * 32u + 16u) * 4u;
    EXPECT_EQ(std::to_integer<unsigned>(pixels[inside]), 255);
    EXPECT_NE(std::to_integer<unsigned>(pixels[outside]), 255);
}

/// @brief Account every allocation and release in one paint attempt.
class scratch_probe final : public paint_scratch
{
  public:
    std::size_t remaining = 2; ///< Allow bounded allocation before deterministic refusal.
    std::size_t live = 0;      ///< Outstanding scratch allocations.

    void* allocate(std::size_t bytes) noexcept override
    {
        if (remaining == 0)
        {
            return nullptr;
        }

        --remaining;
        auto* data = ::operator new(bytes, std::nothrow);
        live += data != nullptr;
        return data;
    } ///< Use real scratch storage for every accepted request.

    void release(void* data) noexcept override
    {
        --live;
        ::operator delete(data);
    } ///< Every accepted allocation must be returned.
};

/// @brief Every scratch refusal releases CPU preparation without allocating GPU geometry.
TEST_F(pixel_test, ScratchFailuresReleaseStorageAndPermitRetry)
{
    ui::paint_quad quad;
    quad.bounds = quad.clip = {0, 0, 16, 16};
    const paint_list packet{quad.clip, std::span{&quad, 1}};
    const auto target_result =
        resources.try_create_texture({16, 16, renderer::texture_role::color_target});
    ASSERT_TRUE(target_result.has_value());
    const auto target = *target_result.value_if();
    const auto image_result = resources.try_create_texture({1, 1});
    ASSERT_TRUE(image_result.has_value());
    const auto image = *image_result.value_if();
    const auto view_result = resources.try_create_view(image);
    ASSERT_TRUE(view_result.has_value());
    const auto view = *view_result.value_if();
    const std::array bindings{texture_binding{7, view}};
    auto memory = std::make_shared<scratch_probe>();
    auto checked = paint_renderer::create(resources, passes, {}, {},
                                          renderer::texture_format::rgba8_unorm, memory);
    ASSERT_NE(checked.value_if(), nullptr);
    const auto& adapter = **checked.value_if();
    const auto baseline_result = resources.try_statistics();
    ASSERT_TRUE(baseline_result.has_value());
    const auto baseline = baseline_result.value_if()->live_resources;
    for (std::size_t i = 0; i < 2; ++i)
    {
        memory->remaining = i;
        const auto refused =
            (*checked.value_if())->submit_quads(packet, target, {16, 16}, bindings);
        ASSERT_NE(refused.error_if(), nullptr);
        EXPECT_EQ(*refused.error_if(), paint_errc::scratch);
        EXPECT_EQ(memory->live, 0U);
        const auto occupancy_6 = resources.try_statistics();
        ASSERT_TRUE(occupancy_6.has_value());
        EXPECT_EQ(occupancy_6.value_if()->live_resources, baseline);
        EXPECT_EQ(count_of(adapter.last_draws()), 0U);
    }

    memory->remaining = 2;
    EXPECT_TRUE(wait((*checked.value_if())->submit_quads(packet, target, {16, 16}, bindings)));
    EXPECT_EQ(memory->live, 0U);
}

/// @brief Failed pass validation retires an uploaded temporary buffer without leaking its slot.
TEST_F(pixel_test, InvalidTargetReleasesUploadedGeometryAfterItsFence)
{
    const auto node = tree.create();
    ui::paint_style style;
    style.fill = true;
    tree.set_paint(node, style);
    tree.set_viewport({0, 0, 16, 16});
    const auto source = tree.snapshot();
    const auto packet = paint.calculate(source, layout.calculate(source));
    const auto before_result = resources.try_statistics();
    ASSERT_TRUE(before_result.has_value());
    const auto before = before_result.value_if()->live_resources;
    const auto invalid = renderer->submit(packet, {}, {16, 16});
    ASSERT_NE(invalid.error_if(), nullptr);
    EXPECT_EQ(*invalid.error_if(), paint_errc::submission);
    ASSERT_TRUE(graphics.try_wait_idle().has_value());
    ASSERT_TRUE(resources.try_collect().has_value());
    const auto occupancy_7 = resources.try_statistics();
    ASSERT_TRUE(occupancy_7.has_value());
    EXPECT_EQ(occupancy_7.value_if()->live_resources, before);
    const auto occupancy_8 = resources.try_statistics();
    ASSERT_TRUE(occupancy_8.has_value());
    EXPECT_EQ(occupancy_8.value_if()->retired_resources, 0);
    const auto occupancy_9 = resources.try_statistics();
    ASSERT_TRUE(occupancy_9.has_value());
    EXPECT_EQ(occupancy_9.value_if()->pending_transfers, 0);
    EXPECT_EQ(count_of(renderer->last_draws()), 0);
}

/// @brief Constructor rollback frees the first pipeline when the second cannot be admitted.
TEST_F(pixel_test, PipelineAdmissionFailureRollsBackTheFirstPipeline)
{
    renderer::pass_renderer limited{resources, {1}};
    const auto exhausted = paint_renderer::create(resources, limited);
    ASSERT_NE(exhausted.error_if(), nullptr);
    EXPECT_EQ(*exhausted.error_if(), paint_errc::pipeline);
    ASSERT_TRUE(limited.try_collect().has_value());
    const auto compiled_pipeline = limited.try_create_pipeline({});
    ASSERT_NE(compiled_pipeline.value_if(), nullptr);
    const auto replacement = *compiled_pipeline.value_if();
    EXPECT_NE(replacement.owner, 0);
    ASSERT_TRUE(limited.try_release(replacement).has_value());
}
} // namespace atlas::ui_renderer::tests
