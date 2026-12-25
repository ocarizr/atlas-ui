/** @file @brief Ready-job failures log through injected destinations without implicit storage. */
#include "../diagnostics/recorded_text.hpp"
#include <atlas/renderer_content/loader.hpp>
#include <gtest/gtest.h>

namespace atlas::renderer_content::tests
{
/// @brief In-memory output observed only after the callback future and logger flush complete.
class memory_output final : public diagnostics::log_output
{
  public:
    bool append(std::string_view text) noexcept override
    {
        return content.append(text);
    } ///< Append serialized logs.

    bool flush() noexcept override
    {
        return true;
    } ///< No external backend to flush.

    test_support::recorded_text content; ///< Isolated captured messages.
};

/// @brief Deterministic failure distinguishes codec failure logging from acquisition failure.
class failing_decoder final : public image_decoder
{
  public:
    decoded_image decode(std::span<const std::uint8_t>, const image_limits&,
                         std::shared_ptr<std::pmr::memory_resource>, std::stop_token) const override
    {
        return decoded_image::failure(decode_errc::codec);
    } ///< Never publishes partially decoded pixels.
};

/// @brief Failure scopes log even when profiling probes are compiled out.
TEST(content_diagnostics, logs_decode_failure_with_injected_output)
{
    jobs::job_system pool{1};
    auto bytes = std::make_shared<const streaming::asset_bytes>(streaming::asset_bytes{1});
    streaming::asset_streamer streamer{pool, {{"image", streaming::memory_asset{bytes}}}};
    auto output = std::make_shared<memory_output>();
    auto log = std::make_shared<diagnostics::logger>(diagnostics::logging_options{}, output);
    content_loader loader{streamer, std::make_shared<failing_decoder>(), {}, {log, {}}};
    auto request = loader.read_image({"image", 0, 1});
    const auto decode = request.get();
    ASSERT_NE(decode.error_if(), nullptr);
    EXPECT_EQ(decode.error_if()->code, content_errc::decode);
    log->flush();
    EXPECT_NE(output->content.view().find("content.image.decode"), std::string::npos);
    EXPECT_NE(output->content.view().find("Content loader initialized"), std::string::npos);
}
} // namespace atlas::renderer_content::tests
