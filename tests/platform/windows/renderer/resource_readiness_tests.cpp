/** @file @brief Data readiness and allocation-retirement fences serve distinct contracts. */
#include "resource_test_support.hpp"

namespace atlas::renderer::tests
{
/// @brief The store pins the native device and CPU allocator beyond their public facade owners.
TEST(resource_store_lifetime_tests, retains_device_and_pmr_through_final_release)
{
    auto memory = std::make_shared<std::pmr::synchronized_pool_resource>();
    std::weak_ptr<std::pmr::memory_resource> retained = memory;
    auto graphics = std::make_unique<device>(device_options{adapter_preference::software}, memory);
    auto store = std::make_unique<resource_store>(*graphics);
    const auto buffer_result = store->try_create_buffer({4});
    ASSERT_TRUE(buffer_result.has_value());
    const auto buffer = *buffer_result.value_if();
    const std::array data{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
    const auto uploaded_result = store->try_upload(buffer, data);
    ASSERT_TRUE(uploaded_result.has_value());
    const auto uploaded = *uploaded_result.value_if();
    memory.reset();
    graphics.reset();
    EXPECT_FALSE(retained.expired());
    ASSERT_TRUE(store->try_wait(uploaded).has_value());
    const auto readback = store->try_readback(buffer);
    ASSERT_TRUE(readback.has_value());
    EXPECT_EQ(*readback.value_if(), std::vector<std::byte>(data.begin(), data.end()));
    store.reset();
    EXPECT_TRUE(retained.expired());
}

/// @brief Subsequent GPU reads extend lifetime without undoing a completed initialization upload.
TEST_F(resource_test, completed_upload_remains_ready_during_later_gpu_use)
{
    const auto buffer_result = resources.try_create_buffer({4});
    ASSERT_TRUE(buffer_result.has_value());
    const auto buffer = *buffer_result.value_if();
    const std::array data{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
    const auto queued = resources.try_upload(buffer, data);
    ASSERT_TRUE(queued.has_value());
    ASSERT_TRUE(resources.try_wait(*queued.value_if()).has_value());
    const auto initialized = resources.try_ready(buffer);
    ASSERT_TRUE(initialized.has_value());
    ASSERT_TRUE(*initialized.value_if());
    gpu_gate gate{graphics};
    ASSERT_TRUE(gate.ready());
    const auto using_resource_result =
        resources.try_transition(buffer, resource_state::copy_source);
    ASSERT_TRUE(using_resource_result.has_value());
    const auto using_resource = *using_resource_result.value_if();
    ASSERT_TRUE(resources.try_mark_used(buffer, using_resource).has_value());
    const auto initialized_2 = resources.try_ready(buffer);
    ASSERT_TRUE(initialized_2.has_value());
    EXPECT_TRUE(*initialized_2.value_if());
    const auto progress = resources.try_completed(using_resource);
    ASSERT_TRUE(progress.has_value());
    EXPECT_FALSE(*progress.value_if());
    ASSERT_TRUE(resources.try_release(buffer).has_value());
    ASSERT_TRUE(resources.try_collect().has_value());
    const auto occupancy = resources.try_statistics();
    ASSERT_TRUE(occupancy.has_value());
    EXPECT_EQ(occupancy.value_if()->retired_resources, 1U);
    gate.open();
    ASSERT_TRUE(resources.try_wait(using_resource).has_value());
    const auto occupancy_2 = resources.try_statistics();
    ASSERT_TRUE(occupancy_2.has_value());
    EXPECT_EQ(occupancy_2.value_if()->retired_resources, 0U);
}
} // namespace atlas::renderer::tests
