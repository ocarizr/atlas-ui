/** @file @brief Device loss is typed and terminal, while teardown releases invalid native
 * resources. */
#include "checked_error.hpp"
#include "native_renderer.hpp"
#include <atlas/renderer/resources.hpp>
#include <gtest/gtest.h>

namespace atlas::renderer::tests
{
/// @brief Explicit D3D12 removal is isolated to this test device, not the physical adapter.
TEST(device_loss, reports_original_reason_and_rejects_further_resource_use)
{
    device graphics{{adapter_preference::software}};
    resource_store resources{graphics};
    const auto buffer_result = resources.try_create_buffer({4});
    ASSERT_TRUE(buffer_result.has_value());
    const auto buffer = *buffer_result.value_if();
    const auto healthy = graphics.try_status();
    ASSERT_TRUE(healthy.has_value());
    EXPECT_FALSE(healthy.value_if()->lost());
    auto native = std::static_pointer_cast<detail::native_device>(
        detail::device_access::try_retain(graphics));
    detail::com_ptr<ID3D12Device5> removable;
    ASSERT_TRUE(SUCCEEDED(native->gpu.As(&removable)));
    removable->RemoveDevice();
    const auto lost = graphics.try_status();
    ASSERT_TRUE(lost.has_value());
    EXPECT_TRUE(lost.value_if()->lost());
    EXPECT_NE(lost.value_if()->native_code, 0U);
    EXPECT_EQ(error_of(graphics.try_wait_idle()), device_errc::lost);
    EXPECT_EQ(error_of(resources.try_ready(buffer)), resource_errc::device_lost);
    EXPECT_EQ(error_of(resources.try_completed({})), resource_errc::device_lost);
    EXPECT_EQ(error_of(resources.try_create_buffer({4})), resource_errc::device_lost);
    EXPECT_EQ(error_of(resources.try_transition(buffer, resource_state::copy_source)),
              resource_errc::device_lost);
}

/// @brief UINT64_MAX is a removal sentinel and must never be emitted as an ordinary fence value.
TEST(device_loss, rejects_fence_timeline_exhaustion_before_signal)
{
    device graphics{{adapter_preference::software}};
    auto native = std::static_pointer_cast<detail::native_device>(
        detail::device_access::try_retain(graphics));
    resource_store resources{graphics};
    const auto created = resources.try_create_buffer({4});
    ASSERT_TRUE(created.has_value());
    const auto previous = native->next_fence;
    native->next_fence = UINT64_MAX - 1;
    EXPECT_EQ(error_of(native->try_signal()), device_errc::timeline_exhausted);
    const std::array<std::byte, 4> payload{};
    const auto uploaded = resources.try_upload(*created.value_if(), payload);
    native->next_fence = previous;
    EXPECT_EQ(error_of(uploaded), resource_errc::timeline_exhausted);
    const auto state = resources.try_state(*created.value_if());
    ASSERT_TRUE(state.has_value());
    EXPECT_EQ(*state.value_if(), resource_state::copy_destination);
}
} // namespace atlas::renderer::tests
