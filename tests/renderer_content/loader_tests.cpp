/** @file @brief Async content uses ready jobs, propagates failure and owns callback payloads. */
#include <atlas/renderer_content/loader.hpp>
#include <gtest/gtest.h>
#include <sstream>

namespace atlas::renderer_content::tests
{
/// @brief Decode a fixed pixel and record that execution entered a worker, without storage access.
class pixel_decoder final : public image_decoder
{
  public:
    decoded_image decode(std::span<const std::uint8_t> bytes, const image_limits& limits,
                         std::shared_ptr<std::pmr::memory_resource> memory,
                         std::stop_token stop) const override
    {
        EXPECT_FALSE(jobs::is_coordinator_thread());
        if (stop.stop_requested())
        {
            return decoded_image::failure(decode_errc::cancelled);
        }

        if (bytes.size() != 4)
        {
            return decoded_image::failure(decode_errc::invalid_input);
        }

        auto image = std::make_shared<image_data>(std::move(memory));
        image->width = image->height = 1;
        for (auto value : bytes)
        {
            image->pixels.push_back(static_cast<std::byte>(value));
        }

        if (!image->try_validate(limits).has_value())
        {
            return decoded_image::failure(decode_errc::over_budget);
        }

        return decoded_image::success(std::move(image));
    } ///< Simulate reentrant buffer-only CPU decoding.
};

/// @brief Shared application pool and memory sources are isolated per test.
class loader_test : public ::testing::Test
{
  protected:
    jobs::job_system pool{2}; ///< Only application-owned CPU workers.
    /// @brief Immutable in-memory source owned independently of returned decoded pixels.
    std::shared_ptr<const streaming::asset_bytes> bytes =
        std::make_shared<const streaming::asset_bytes>(streaming::asset_bytes{1, 2, 3, 4});
    streaming::asset_streamer streamer{
        pool,
        {{"pixel", streaming::memory_asset{bytes}}}}; ///< Isolated catalog and delivery owner.
    content_loader loader{streamer, std::make_shared<pixel_decoder>()}; ///< Injected strategy.
};

/// @brief A successful decode owns its pixels after callback completion and loader destruction.
TEST_F(loader_test, returns_owned_image_from_ready_job)
{
    auto request = loader.read_image({"pixel", 0, 4});
    const auto result = request.get();
    ASSERT_TRUE(result.has_value());
    const auto& image = *result.value_if();
    ASSERT_TRUE(image);
    EXPECT_EQ(image->pixels.size(), 4U);
    EXPECT_EQ(image->pixels[2], std::byte{3});
    EXPECT_EQ(streamer.statistics().resident_bytes, 0U);
}

/// @brief Original acquisition errors reach the request rather than becoming an empty image.
TEST_F(loader_test, propagates_missing_asset)
{
    auto request = loader.read_image({"missing", 0, 4});
    streamer.shutdown();
    const auto outcome = request.outcome().value_or(streaming::read_outcome{});
    EXPECT_TRUE(outcome.delivered());
    EXPECT_EQ(outcome.failure, streaming::read_errc::not_found);
    const auto result = request.get();
    ASSERT_NE(result.error_if(), nullptr);
    EXPECT_EQ(result.error_if()->acquisition, streaming::read_errc::not_found);
}

/// @brief Rejected requests never wait for callbacks and only report the cause once.
TEST_F(loader_test, closed_streamer_rejects_before_delivery)
{
    streamer.shutdown();
    auto request = loader.read_image({"pixel", 0, 4});
    EXPECT_TRUE(request.ready());
    EXPECT_FALSE(request.outcome());
    const auto rejected = request.get();
    ASSERT_NE(rejected.error_if(), nullptr);
    EXPECT_EQ(rejected.error_if()->admission, streaming::admission_errc::closed);
    EXPECT_FALSE(request.valid());
    const auto repeated = request.get();
    ASSERT_NE(repeated.error_if(), nullptr);
    EXPECT_EQ(repeated.error_if()->code, content_errc::invalid_request);
}

/// @brief A worker cannot consume a ticket even after publication.
TEST_F(loader_test, worker_refusal_preserves_ticket)
{
    auto request = loader.read_image({"pixel", 0, 4});
    streamer.shutdown();
    auto job = pool.dispatcher().try_run("worker consume", &request,
                                         [](jobs::job_context&, image_request* pending)
                                         {
                                             const auto result = pending->get();
                                             ASSERT_NE(result.error_if(), nullptr);
                                             EXPECT_EQ(result.error_if()->code,
                                                       content_errc::wrong_thread);
                                         });
    ASSERT_TRUE(job.wait_result().has_value());
    EXPECT_TRUE(request.get().has_value());
}

/// @brief Output caps are checked by the decoder before publishing successful content.
TEST_F(loader_test, propagates_decode_failure)
{
    auto request = loader.read_image({"pixel", 0, 3});
    const auto decode = request.get();
    ASSERT_NE(decode.error_if(), nullptr);
    EXPECT_EQ(decode.error_if()->code, content_errc::decode);
}

/// @brief Cancellation remains observable even if the short decode raced with the stop request.
TEST_F(loader_test, cancellation_never_publishes_a_consumable_image)
{
    auto request = loader.read_image({"pixel", 0, 4});
    request.cancel();
    const auto cancelled = request.get();
    ASSERT_NE(cancelled.error_if(), nullptr);
    EXPECT_EQ(cancelled.error_if()->code, content_errc::cancelled);
}

/// @brief Shader admission refuses an empty or oversized source before storage work.
TEST_F(loader_test, rejects_invalid_shader_ranges)
{
    const auto empty_shader = loader.read_shader({"pixel", 0, 0}).get();
    ASSERT_NE(empty_shader.error_if(), nullptr);
    EXPECT_EQ(empty_shader.error_if()->code, content_errc::empty_shader);
    const auto oversized_shader = loader.read_shader({"pixel", 0, 1024 * 1024 + 1}).get();
    ASSERT_NE(oversized_shader.error_if(), nullptr);
    EXPECT_EQ(oversized_shader.error_if()->code, content_errc::oversized_shader);
}

/// @brief Source preparation preserves text, removes BOM and rejects embedded NUL data.
TEST_F(loader_test, prepares_bounded_shader_source_without_direct_storage)
{
    auto text = std::make_shared<const streaming::asset_bytes>(
        streaming::asset_bytes{0xEF, 0xBB, 0xBF, 'x'});
    auto invalid =
        std::make_shared<const streaming::asset_bytes>(streaming::asset_bytes{'x', 0, 'y'});
    streaming::asset_streamer source{
        pool,
        {{"text", streaming::memory_asset{text}}, {"invalid", streaming::memory_asset{invalid}}}};
    content_loader consumer{source, std::make_shared<pixel_decoder>()};
    auto valid = consumer.read_shader({"text", 0, 4});
    const auto prepared = valid.get();
    ASSERT_TRUE(prepared.has_value());
    EXPECT_EQ(*prepared.value_if(), "x");
    auto bad = consumer.read_shader({"invalid", 0, 3});
    const auto embedded_nul = bad.get();
    ASSERT_NE(embedded_nul.error_if(), nullptr);
    EXPECT_EQ(embedded_nul.error_if()->code, content_errc::embedded_nul);
}

/// @brief Accepted callbacks retain the decoder independently of the short-lived facade.
TEST_F(loader_test, request_outlives_loader_and_retains_allocator)
{
    auto memory = std::make_shared<std::pmr::synchronized_pool_resource>();
    const std::weak_ptr<std::pmr::memory_resource> lifetime{memory};
    auto request = [&]
    {
        content_loader temporary{streamer, std::make_shared<pixel_decoder>(), memory};
        return temporary.read_image({"pixel", 0, 4});
    }();
    memory.reset();
    auto result = request.get();
    ASSERT_TRUE(result.has_value());
    auto image = std::move(*result.value_if());
    EXPECT_FALSE(lifetime.expired());
    EXPECT_EQ(image->pixels.get_allocator().resource(), image->memory.get());
    image.reset();
    streamer.shutdown();
    EXPECT_TRUE(lifetime.expired());
}

/// @brief Successful and failing ready delivery use the same injected CPU capture policy.
TEST_F(loader_test, captures_decode_and_prepare_with_optional_failure_events)
{
    auto capture = std::make_shared<diagnostics::profiler>();
    content_loader observed{streamer, std::make_shared<pixel_decoder>(), {}, {{}, capture}};
    auto success = observed.read_image({"pixel", 0, 4});
    EXPECT_TRUE(success.get().has_value());
    auto failure = observed.read_image({"pixel", 0, 3});
    const auto decode = failure.get();
    ASSERT_NE(decode.error_if(), nullptr);
    EXPECT_EQ(decode.error_if()->code, content_errc::decode);
    auto shader = observed.read_shader({"pixel", 0, 4});
    const auto text = shader.get();
    ASSERT_TRUE(text.has_value());
    EXPECT_EQ(text.value_if()->size(), 4U);
    std::ostringstream trace;
    EXPECT_TRUE(capture->write_chrome_trace(trace));
    for (const auto* name :
         {"content.image.request", "content.image.decode", "content.shader.prepare"})
    {
        EXPECT_EQ(trace.str().find(name) != std::string::npos,
                  diagnostics::instrumentation_enabled);
    }

    EXPECT_EQ(trace.str().find("\"result\":\"failed\"") != std::string::npos,
              diagnostics::instrumentation_enabled);
    EXPECT_EQ(capture->statistics().errors, 0U);
}

/// @brief Moving a request transfers cancellation ownership; the old handle remains safely
/// inspectable.
TEST_F(loader_test, moved_request_can_be_inspected_and_cancelled_safely)
{
    auto source = loader.read_image({"pixel", 0, 4});
    EXPECT_TRUE(source.valid());
    auto destination = std::move(source);
    // Explicitly exercise the documented moved-from inspection/cancellation contract.
    // NOLINTBEGIN(clang-analyzer-cplusplus.Move,bugprone-use-after-move)
    EXPECT_FALSE(source.valid());
    EXPECT_FALSE(source.ready());
    EXPECT_FALSE(source.outcome());
    EXPECT_FALSE(source.get().has_value());
    source.cancel();
    // NOLINTEND(clang-analyzer-cplusplus.Move,bugprone-use-after-move)
    EXPECT_TRUE(destination.valid());
    EXPECT_TRUE(destination.get().has_value());
    EXPECT_FALSE(destination.valid());
    EXPECT_FALSE(destination.ready());
    EXPECT_FALSE(destination.get().has_value());
}
} // namespace atlas::renderer_content::tests
