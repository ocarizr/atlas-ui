/** @file @brief Real loose-image decoding, GPU retention and exact pipeline cache ownership. */
#include "resource_test_support.hpp"
#include <atlas/renderer_content/gpu_content.hpp>
#include <atlas/renderer_content/loader.hpp>
#include <future>
#include <sstream>

namespace atlas::renderer_content::tests
{
/// @brief Isolated WARP rendering plus application-owned streaming workers.
class native_content_test : public ::testing::Test
{
  protected:
    jobs::job_system pool{2}; ///< Persistent application pool.
    /// @brief Actual loose-file acquisition crosses the native streamer adapter.
    streaming::asset_streamer streamer{
        pool,
        {{"image",
          streaming::loose_file_asset{std::filesystem::path{ATLAS_CONTENT_ASSETS} / "checker.bmp"}},
         {"shader",
          streaming::loose_file_asset{std::filesystem::path{ATLAS_CONTENT_ASSETS} / "quad.hlsl"}}}};
    content_loader loader{streamer, make_image_decoder()}; ///< WIC sees only streamer bytes.
    renderer::device graphics{{renderer::adapter_preference::software}}; ///< Pixel reference.
    renderer::resource_store resources{graphics}; ///< Independent storage and GPU boundaries.
    renderer::pass_renderer passes{resources};    ///< Generic draw submission.

    void TearDown() override
    {
        ASSERT_TRUE(graphics.try_wait_idle().has_value());
        ASSERT_TRUE(resources.try_collect().has_value());
        const auto errors = graphics.try_debug_error_count();
        ASSERT_TRUE(errors.has_value());
        EXPECT_EQ(*errors.value_if(), 0U);
    } ///< Drain before checking native validation.

    std::shared_ptr<const image_data> image()
    {
        auto request = loader.read_image({"image", 0, 70});
        auto result = request.get();
        EXPECT_TRUE(result.has_value());
        return result.has_value() ? std::move(*result.value_if()) : nullptr;
    } ///< Decode the checked-in two-by-two BMP through actual loose-file acquisition.
};

/// @brief Pixel order, stride and RGB channel conversion are normalized by the selected adapter.
TEST_F(native_content_test, decodes_loose_image_into_tight_rgba)
{
    const auto decoded = image();
    ASSERT_TRUE(decoded);
    EXPECT_EQ(decoded->width, 2U);
    EXPECT_EQ(decoded->height, 2U);
    const std::vector<std::byte> expected{
        std::byte{255}, std::byte{0},   std::byte{0},   std::byte{255},
        std::byte{0},   std::byte{255}, std::byte{0},   std::byte{255},
        std::byte{0},   std::byte{0},   std::byte{255}, std::byte{255},
        std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}};
    EXPECT_EQ(std::vector(decoded->pixels.begin(), decoded->pixels.end()), expected);
}

/// @brief Pending uploads retain decoded data; polling actual fence completion releases it.
TEST_F(native_content_test, retains_pixels_until_upload_fence_and_retires_views)
{
    renderer::tests::gpu_gate gate{graphics};
    auto decoded = image();
    ASSERT_TRUE(decoded);
    const std::weak_ptr<const image_data> lifetime{decoded};
    auto created = texture_upload::create(resources, decoded);
    ASSERT_TRUE(created.has_value());
    auto& upload = **created.value_if();
    decoded.reset();
    EXPECT_FALSE(upload.ready());
    EXPECT_FALSE(lifetime.expired());
    EXPECT_FALSE(upload.binding().has_value());
    gate.open();
    ASSERT_TRUE(graphics.try_wait_idle().has_value());
    EXPECT_TRUE(upload.ready());
    EXPECT_TRUE(lifetime.expired());
    const auto bound = upload.binding();
    ASSERT_TRUE(bound.has_value());
    const auto binding = *bound.value_if();
    const auto readback = resources.try_readback(binding.texture);
    ASSERT_TRUE(readback.has_value());
    EXPECT_EQ(readback.value_if()->size(), 16U);
    ASSERT_TRUE(upload.cancel().has_value());
    EXPECT_FALSE(upload.ready());
    EXPECT_FALSE(upload.binding().has_value());
    ASSERT_TRUE(resources.try_collect().has_value());
    const auto occupancy = resources.try_statistics();
    ASSERT_TRUE(occupancy.has_value());
    EXPECT_EQ(occupancy.value_if()->live_resources, 0U);
    const auto occupancy_2 = resources.try_statistics();
    ASSERT_TRUE(occupancy_2.has_value());
    EXPECT_EQ(occupancy_2.value_if()->live_descriptors, 0U);
}

/// @brief Cancellation invalidates immediately without freeing in-flight native storage.
TEST_F(native_content_test, cancel_pending_upload_defers_native_reclamation)
{
    renderer::tests::gpu_gate gate{graphics};
    auto created = texture_upload::create(resources, image());
    ASSERT_TRUE(created.has_value());
    auto& upload = **created.value_if();
    ASSERT_TRUE(upload.cancel().has_value());
    ASSERT_TRUE(resources.try_collect().has_value());
    const auto occupancy_3 = resources.try_statistics();
    ASSERT_TRUE(occupancy_3.has_value());
    EXPECT_EQ(occupancy_3.value_if()->retired_resources, 1U);
    const auto occupancy_4 = resources.try_statistics();
    ASSERT_TRUE(occupancy_4.has_value());
    EXPECT_GT(occupancy_4.value_if()->staging_bytes, 0U);
    gate.open();
    ASSERT_TRUE(graphics.try_wait_idle().has_value());
    ASSERT_TRUE(resources.try_collect().has_value());
    const auto occupancy_5 = resources.try_statistics();
    ASSERT_TRUE(occupancy_5.has_value());
    EXPECT_EQ(occupancy_5.value_if()->allocation_bytes, 0U);
    const auto occupancy_6 = resources.try_statistics();
    ASSERT_TRUE(occupancy_6.has_value());
    EXPECT_EQ(occupancy_6.value_if()->staging_bytes, 0U);
}

/// @brief Exact descriptions reuse one PSO; capacity and clear remain explicit ownership decisions.
TEST_F(native_content_test, cache_reuses_exact_inputs_and_retires_cleared_handles)
{
    pipeline_cache cache{passes, 1};
    const auto initial = cache.get({});
    ASSERT_TRUE(initial.has_value());
    const auto first = *initial.value_if();
    const auto hit = cache.get({});
    ASSERT_TRUE(hit.has_value());
    EXPECT_EQ(first, *hit.value_if());
    EXPECT_EQ(cache.size(), 1U);
    renderer::pipeline_description different;
    different.blend = renderer::blend_mode::straight_alpha;
    const auto full = cache.get(different);
    ASSERT_NE(full.error_if(), nullptr);
    EXPECT_EQ(*full.error_if(), renderer::resource_errc::capacity_exceeded);
    EXPECT_FALSE(passes.try_release({first.owner, first.index, first.generation + 1}).has_value());
    ASSERT_TRUE(cache.clear().has_value());
    EXPECT_EQ(cache.size(), 0U);
    EXPECT_FALSE(passes.try_release(first).has_value());
}

/// @brief Failed compilation publishes no entry and does not exhaust cache capacity.
TEST_F(native_content_test, cache_does_not_remember_compile_failure)
{
    pipeline_cache cache{passes, 1};
    renderer::pipeline_description invalid;
    invalid.program = renderer::shader_program::custom;
    invalid.source = "invalid shader";
    EXPECT_FALSE(cache.get(invalid).has_value());
    EXPECT_EQ(cache.size(), 0U);
    EXPECT_TRUE(cache.get({}).has_value());
}

/// @brief Cached hits must reject foreign threads just like native pipeline creation does.
TEST_F(native_content_test, cache_hits_enforce_coordinator_ownership)
{
    pipeline_cache cache{passes};
    ASSERT_TRUE(cache.get({}).has_value());
    auto result = std::async(std::launch::async,
                             [&]
                             {
                                 const auto hit = cache.get({});
                                 ASSERT_NE(hit.error_if(), nullptr);
                                 EXPECT_EQ(*hit.error_if(), renderer::resource_errc::wrong_thread);
                             });
    result.get();
}

/// @brief Both target encoding and the material root signature affect the cache key.
TEST_F(native_content_test, cache_separates_target_encoding_and_material_bindings)
{
    pipeline_cache cache{passes};
    renderer::pipeline_description description;
    description.program = renderer::shader_program::custom;
    auto prepared = loader.read_shader({"shader", 0, ATLAS_CONTENT_SHADER_SIZE}).get();
    ASSERT_TRUE(prepared.has_value());
    description.source = std::move(*prepared.value_if());
    const auto linear = cache.get(description);
    ASSERT_TRUE(linear.has_value());
    description.color_format = renderer::texture_format::rgba8_srgb;
    const auto srgb = cache.get(description);
    ASSERT_TRUE(srgb.has_value());
    description.pixel_parameters = true;
    const auto material = cache.get(description);
    ASSERT_TRUE(material.has_value());
    EXPECT_NE(*linear.value_if(), *srgb.value_if());
    EXPECT_NE(*srgb.value_if(), *material.value_if());
    const auto hit = cache.get(description);
    ASSERT_TRUE(hit.has_value());
    EXPECT_EQ(*hit.value_if(), *material.value_if());
    EXPECT_EQ(cache.size(), 3U);
}

/// @brief Upload selects a view interpretation without changing the encoded source bytes.
TEST_F(native_content_test, uploads_decoded_rgba_with_explicit_srgb_encoding)
{
    const auto decoded = image();
    ASSERT_TRUE(decoded);
    const auto bad =
        texture_upload::create(resources, decoded, {}, renderer::texture_format::r8_unorm);
    ASSERT_NE(bad.error_if(), nullptr);
    EXPECT_EQ(*bad.error_if(), renderer::resource_errc::invalid_description);
    const auto occupancy_7 = resources.try_statistics();
    ASSERT_TRUE(occupancy_7.has_value());
    EXPECT_EQ(occupancy_7.value_if()->live_resources, 0U);
    auto created =
        texture_upload::create(resources, decoded, {}, renderer::texture_format::rgba8_srgb);
    ASSERT_TRUE(created.has_value());
    auto& upload = **created.value_if();
    ASSERT_TRUE(graphics.try_wait_idle().has_value());
    const auto bound = upload.binding();
    ASSERT_TRUE(bound.has_value());
    const auto readback_2 = resources.try_readback(bound.value_if()->texture);
    ASSERT_TRUE(readback_2.has_value());
    EXPECT_EQ(*readback_2.value_if(), std::vector(decoded->pixels.begin(), decoded->pixels.end()));
}

/// @brief The complete loose-image/shader path renders exact sampled pixels through generic draws.
TEST_F(native_content_test, streamed_content_renders_a_textured_primitive)
{
    const auto decoded = image();
    ASSERT_TRUE(decoded);
    auto created = texture_upload::create(resources, decoded);
    ASSERT_TRUE(created.has_value());
    auto& upload = **created.value_if();
    ASSERT_TRUE(graphics.try_wait_idle().has_value());
    const auto bound = upload.binding();
    ASSERT_TRUE(bound.has_value());
    const auto binding = *bound.value_if();
    auto source = loader.read_shader({"shader", 0, ATLAS_CONTENT_SHADER_SIZE});
    renderer::pipeline_description description;
    description.program = renderer::shader_program::custom;
    auto prepared = source.get();
    ASSERT_TRUE(prepared.has_value());
    description.source = std::move(*prepared.value_if());
    description.linear_sampling = false;
    pipeline_cache cache{passes};
    const std::array<renderer::vertex, 3> vertices{{{{-1, -1, 0}, {1, 1, 1, 1}, {0, 1}},
                                                    {{-1, 3, 0}, {1, 1, 1, 1}, {0, -1}},
                                                    {{3, -1, 0}, {1, 1, 1, 1}, {2, 1}}}};
    const auto geometry_result = resources.try_create_buffer({sizeof(vertices)});
    ASSERT_TRUE(geometry_result.has_value());
    const auto geometry = *geometry_result.value_if();
    ASSERT_TRUE(resources.try_upload(geometry, std::as_bytes(std::span{vertices})).has_value());
    renderer::draw_packet draw;
    const auto pipeline = cache.get(description);
    ASSERT_TRUE(pipeline.has_value());
    draw.pipeline = *pipeline.value_if();
    draw.vertices = geometry;
    draw.texture = binding.view;
    draw.vertex_count = 3;
    renderer::pass_description pass;
    const auto created_texture =
        resources.try_create_texture({2, 2, renderer::texture_role::color_target});
    ASSERT_TRUE(created_texture.has_value());
    pass.color.target = *created_texture.value_if();
    pass.draws.push_back(draw);
    const std::array plan{pass};
    const auto initial_frame = renderer::frame_plan::try_create(plan);
    ASSERT_NE(initial_frame.value_if(), nullptr);
    const auto initial_submission = passes.try_submit(*initial_frame.value_if());
    ASSERT_NE(initial_submission.value_if(), nullptr);
    ASSERT_TRUE(resources.try_wait(*initial_submission.value_if()).has_value());
    const auto readback_3 = resources.try_readback(pass.color.target);
    ASSERT_TRUE(readback_3.has_value());
    EXPECT_EQ(*readback_3.value_if(), std::vector(decoded->pixels.begin(), decoded->pixels.end()));
}

/// @brief WIC rejects corrupt buffers and checks cancellation before native conversion.
TEST_F(native_content_test, rejects_corruption_and_output_limits)
{
    const std::array<std::uint8_t, 4> invalid{1, 2, 3, 4};
    const auto decoder = make_image_decoder();
    const auto broken = decoder->decode(invalid, {}, {}, {});
    ASSERT_NE(broken.error_if(), nullptr);
    EXPECT_EQ(*broken.error_if(), decode_errc::codec);
    auto limited = loader.read_image({"image", 0, 70}, {1, 4});
    const auto refused = limited.get();
    ASSERT_NE(refused.error_if(), nullptr);
    EXPECT_EQ(refused.error_if()->decode, decode_errc::over_budget);
    std::stop_source stop;
    stop.request_stop();
    const auto cancelled = decoder->decode(invalid, {}, {}, stop.get_token());
    ASSERT_NE(cancelled.error_if(), nullptr);
    EXPECT_EQ(*cancelled.error_if(), decode_errc::cancelled);
}

/// @brief Descriptor failure after upload admission rolls back handles but preserves GPU staging.
TEST_F(native_content_test, failed_view_admission_retires_partial_upload)
{
    renderer::resource_limits limits;
    limits.max_descriptors = 1;
    renderer::resource_store bounded{graphics, limits};
    const auto occupied_result = bounded.try_create_texture({1, 1});
    ASSERT_TRUE(occupied_result.has_value());
    const auto occupied = *occupied_result.value_if();
    const auto view_result = bounded.try_create_view(occupied);
    ASSERT_TRUE(view_result.has_value());
    const auto view = *view_result.value_if();
    const auto failed = texture_upload::create(bounded, image());
    ASSERT_NE(failed.error_if(), nullptr);
    EXPECT_EQ(*failed.error_if(), renderer::resource_errc::capacity_exceeded);
    ASSERT_TRUE(graphics.try_wait_idle().has_value());
    ASSERT_TRUE(bounded.try_collect().has_value());
    const auto occupancy_8 = bounded.try_statistics();
    ASSERT_TRUE(occupancy_8.has_value());
    EXPECT_EQ(occupancy_8.value_if()->live_resources, 1U);
    const auto occupancy_9 = bounded.try_statistics();
    ASSERT_TRUE(occupancy_9.has_value());
    EXPECT_EQ(occupancy_9.value_if()->retired_resources, 0U);
    const auto occupancy_10 = bounded.try_statistics();
    ASSERT_TRUE(occupancy_10.has_value());
    EXPECT_EQ(occupancy_10.value_if()->staging_bytes, 0U);
    ASSERT_TRUE(bounded.try_release(view).has_value());
    ASSERT_TRUE(bounded.try_release(occupied).has_value());
}

/// @brief GPU orchestration emits CPU scopes only under the configured capture policy.
TEST_F(native_content_test, captures_upload_and_pipeline_cache_operations)
{
    auto capture = std::make_shared<diagnostics::profiler>();
    {
        pipeline_cache cache{passes, 1, {{}, capture}};
        ASSERT_TRUE(cache.get({}).has_value());
        auto created = texture_upload::create(resources, image(), {{}, capture});
        ASSERT_TRUE(created.has_value());
        auto& upload = **created.value_if();
        ASSERT_TRUE(graphics.try_wait_idle().has_value());
        EXPECT_TRUE(upload.ready());
    }
    std::ostringstream trace;
    EXPECT_TRUE(capture->write_chrome_trace(trace));
    for (const auto* name : {"content.texture.upload", "content.texture.retire",
                             "content.pipeline.get", "content.pipeline.clear"})
    {
        EXPECT_EQ(trace.str().find(name) != std::string::npos,
                  diagnostics::instrumentation_enabled);
    }
}
} // namespace atlas::renderer_content::tests
