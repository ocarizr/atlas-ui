/** @file @brief Renderer configuration and frame-data validation without graphics SDK types. */
#include "checked_error.hpp"
#include <atlas/renderer/passes.hpp>
#include <gtest/gtest.h>
#include <limits>

namespace atlas::renderer::tests
{
/// @brief Bound buffering explicitly rather than allowing unbounded CPU/GPU backlog.
class invalid_surface_test : public ::testing::TestWithParam<std::uint32_t>
{
};

/// @brief Supported frame counts are two or three.
TEST_P(invalid_surface_test, rejects_invalid_frame_count)
{
    surface_options options;
    options.frame_count = GetParam();
    EXPECT_FALSE(options.valid());
}

INSTANTIATE_TEST_SUITE_P(bounds, invalid_surface_test, ::testing::Values(0U, 1U, 4U));

/// @brief Nonfinite colors fail before recording native commands.
TEST(renderer_contract_tests, rejects_nonfinite_frame_data)
{
    frame_description frame;
    frame.clear_color[1] = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(frame.valid());
}

/// @brief Positive diagnostic timeout is required before allocating native objects.
TEST(renderer_contract_tests, rejects_zero_gpu_timeout)
{
    device_options options;
    options.gpu_wait_timeout_ms = 0;
    EXPECT_EQ(error_of(device::try_create(options)), device_errc::invalid_options);
}

/// @brief Directly composed owners expose failed admission before any backend dereference.
TEST(renderer_contract_tests, invalid_device_rejects_all_dependent_operations)
{
    device_options options;
    options.gpu_wait_timeout_ms = 0;
    device graphics{options};
    EXPECT_EQ(error_of(graphics.initialization()), device_errc::invalid_options);
    EXPECT_EQ(error_of(graphics.try_status()), device_errc::invalid_options);
    EXPECT_EQ(error_of(graphics.try_wait_idle()), device_errc::invalid_options);
    EXPECT_EQ(error_of(graphics.try_info()), device_errc::invalid_options);
    resource_store resources{graphics};
    EXPECT_EQ(error_of(resources.initialization()), resource_errc::backend_failed);
    EXPECT_EQ(error_of(resources.try_create_buffer({4})), resource_errc::backend_failed);
    EXPECT_EQ(error_of(resources.try_statistics()), resource_errc::backend_failed);
    pass_renderer passes{resources};
    EXPECT_EQ(error_of(passes.try_access()), resource_errc::backend_failed);
    EXPECT_EQ(error_of(passes.try_create_pipeline({})), resource_errc::backend_failed);
}

/// @brief Invalid policies must fail before allocating native graphics objects.
TEST(renderer_contract_tests, rejects_invalid_device_policies)
{
    device_options options;
    // Deliberate invalid input verifies rejection before native allocation.
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    options.adapter = static_cast<adapter_preference>(99);
    EXPECT_EQ(error_of(device::try_create(options)), device_errc::invalid_options);
    options = {};
    // Deliberate invalid input verifies rejection before native allocation.
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    options.debug = static_cast<debug_validation>(99);
    EXPECT_EQ(error_of(device::try_create(options)), device_errc::invalid_options);
    options = {};
    options.gpu_wait_timeout_ms = 0xffffffffU;
    EXPECT_EQ(error_of(device::try_create(options)), device_errc::invalid_options);
}

/// @brief The SDK-free profile explicitly reports unsupported graphics rather than pretending to
/// draw.
TEST(renderer_contract_tests, reports_unavailable_backend)
{
    if (!backend_available())
    {
        EXPECT_EQ(error_of(device::try_create()), device_errc::unavailable);
    }
}
} // namespace atlas::renderer::tests
