/** @file @brief Atomic upload admission, ring reuse and fence-protected lifetime. */
#include "checked_error.hpp"
#include "resource_test_support.hpp"
#include <stop_token>

namespace atlas::renderer::tests
{
/// @brief One batch copies all caller payloads and protects both kinds with one fence.
TEST_F(resource_test, upload_batch_snapshots_mixed_resources_with_one_fence)
{
    const auto buffer_result = resources.try_create_buffer({17});
    ASSERT_TRUE(buffer_result.has_value());
    const auto buffer = *buffer_result.value_if();
    const auto texture_result = resources.try_create_texture({3, 2});
    ASSERT_TRUE(texture_result.has_value());
    const auto texture = *texture_result.value_if();
    std::vector<std::byte> bytes(17, std::byte{0x37});
    std::vector<std::byte> pixels(24, std::byte{0x51});
    const std::array requests{resource_upload{buffer, bytes}, resource_upload{texture, pixels}};
    gpu_gate gate{graphics};
    ASSERT_TRUE(gate.ready());
    const auto token_result = resources.try_upload(requests);
    ASSERT_TRUE(token_result.has_value());
    const auto token = *token_result.value_if();
    const auto occupancy = resources.try_statistics();
    ASSERT_TRUE(occupancy.has_value());
    EXPECT_EQ(occupancy.value_if()->pending_transfers, 1U);
    const auto occupancy_2 = resources.try_statistics();
    ASSERT_TRUE(occupancy_2.has_value());
    EXPECT_EQ(occupancy_2.value_if()->upload_submissions, 1U);
    const auto occupancy_3 = resources.try_statistics();
    ASSERT_TRUE(occupancy_3.has_value());
    EXPECT_EQ(occupancy_3.value_if()->staging_allocations, 1U);
    const auto initialized = resources.try_ready(buffer);
    ASSERT_TRUE(initialized.has_value());
    EXPECT_FALSE(*initialized.value_if());
    const auto initialized_2 = resources.try_ready(texture);
    ASSERT_TRUE(initialized_2.has_value());
    EXPECT_FALSE(*initialized_2.value_if());
    std::fill(bytes.begin(), bytes.end(), std::byte{0});
    std::fill(pixels.begin(), pixels.end(), std::byte{0});
    gate.open();
    ASSERT_TRUE(resources.try_wait(token).has_value());
    const auto readback = resources.try_readback(buffer);
    ASSERT_TRUE(readback.has_value());
    EXPECT_EQ(*readback.value_if(), std::vector<std::byte>(17, std::byte{0x37}));
    const auto readback_2 = resources.try_readback(texture);
    ASSERT_TRUE(readback_2.has_value());
    EXPECT_EQ(*readback_2.value_if(), std::vector<std::byte>(24, std::byte{0x51}));
}

/// @brief Invalid later entries and cancellation leave earlier targets uninitialized.
TEST_F(resource_test, rejected_or_cancelled_batches_publish_no_partial_uploads)
{
    const auto first_result = resources.try_create_buffer({4});
    ASSERT_TRUE(first_result.has_value());
    const auto first = *first_result.value_if();
    const auto second_result = resources.try_create_buffer({4});
    ASSERT_TRUE(second_result.has_value());
    const auto second = *second_result.value_if();
    const std::array bytes{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
    const std::array invalid{resource_upload{first, bytes},
                             resource_upload{second, std::span{bytes}.first(3)}};
    EXPECT_EQ(error_of(resources.try_upload(invalid)), resource_errc::invalid_payload);
    const std::array duplicate{resource_upload{first, bytes}, resource_upload{first, bytes}};
    EXPECT_EQ(error_of(resources.try_upload(duplicate)), resource_errc::duplicate_target);
    EXPECT_EQ(error_of(resources.try_upload(std::span<const resource_upload>{})),
              resource_errc::invalid_batch_size);
    const std::array valid{resource_upload{first, bytes}, resource_upload{second, bytes}};
    std::stop_source cancellation;
    cancellation.request_stop();
    EXPECT_EQ(error_of(resources.try_upload(valid, cancellation.get_token())),
              resource_errc::cancelled);
    const auto occupancy_4 = resources.try_statistics();
    ASSERT_TRUE(occupancy_4.has_value());
    EXPECT_EQ(occupancy_4.value_if()->pending_transfers, 0U);
    const auto occupancy_5 = resources.try_statistics();
    ASSERT_TRUE(occupancy_5.has_value());
    EXPECT_EQ(occupancy_5.value_if()->staging_bytes, 0U);
    const auto occupancy_6 = resources.try_statistics();
    ASSERT_TRUE(occupancy_6.has_value());
    EXPECT_EQ(occupancy_6.value_if()->staging_allocations, 0U);
    const auto occupancy_7 = resources.try_statistics();
    ASSERT_TRUE(occupancy_7.has_value());
    EXPECT_EQ(occupancy_7.value_if()->upload_submissions, 0U);
    const auto scheduled = resources.try_state(first);
    ASSERT_TRUE(scheduled.has_value());
    EXPECT_EQ(*scheduled.value_if(), resource_state::copy_destination);
    const auto initialized_3 = resources.try_ready(first);
    ASSERT_TRUE(initialized_3.has_value());
    EXPECT_FALSE(*initialized_3.value_if());
    const auto queued = resources.try_upload(valid);
    ASSERT_TRUE(queued.has_value());
    ASSERT_TRUE(resources.try_wait(*queued.value_if()).has_value());
    const auto initialized_4 = resources.try_ready(first);
    ASSERT_TRUE(initialized_4.has_value());
    EXPECT_TRUE(*initialized_4.value_if());
    const auto initialized_5 = resources.try_ready(second);
    ASSERT_TRUE(initialized_5.has_value());
    EXPECT_TRUE(*initialized_5.value_if());
}

/// @brief Reclaimed tail space wraps while queued destinations and ranges stay protected.
TEST_F(resource_test, upload_ring_wraps_without_overwriting_an_inflight_range)
{
    resource_store store{graphics, {3, 1, 3, 196608, 16}};
    const auto first_result = store.try_create_buffer({8});
    ASSERT_TRUE(first_result.has_value());
    const auto first = *first_result.value_if();
    const auto second_result = store.try_create_buffer({8});
    ASSERT_TRUE(second_result.has_value());
    const auto second = *second_result.value_if();
    const auto third_result = store.try_create_buffer({8});
    ASSERT_TRUE(third_result.has_value());
    const auto third = *third_result.value_if();
    const std::vector<std::byte> a(8, std::byte{0x31}), b(8, std::byte{0x52});
    const auto queued_2 = store.try_upload(first, a);
    ASSERT_TRUE(queued_2.has_value());
    ASSERT_TRUE(store.try_wait(*queued_2.value_if())
                    .has_value()); // First half is reclaimed, cursor stays at eight.
    gpu_gate gate{graphics};
    ASSERT_TRUE(gate.ready());
    const auto protected_token_result = store.try_upload(second, b);
    ASSERT_TRUE(protected_token_result.has_value());
    const auto protected_token = *protected_token_result.value_if();
    const auto wrapped_result = store.try_upload(third, a);
    ASSERT_TRUE(wrapped_result.has_value());
    const auto wrapped = *wrapped_result.value_if();
    EXPECT_EQ(error_of(store.try_upload(first, b)), resource_errc::staging_budget);
    const auto occupancy_8 = store.try_statistics();
    ASSERT_TRUE(occupancy_8.has_value());
    EXPECT_EQ(occupancy_8.value_if()->staging_bytes, 16U);
    const auto occupancy_9 = store.try_statistics();
    ASSERT_TRUE(occupancy_9.has_value());
    EXPECT_EQ(occupancy_9.value_if()->staging_allocations, 1U);
    const auto progress = store.try_completed(protected_token);
    ASSERT_TRUE(progress.has_value());
    EXPECT_FALSE(*progress.value_if());
    ASSERT_TRUE(store.try_release(third).has_value());
    ASSERT_TRUE(store.try_collect().has_value());
    const auto occupancy_10 = store.try_statistics();
    ASSERT_TRUE(occupancy_10.has_value());
    EXPECT_EQ(occupancy_10.value_if()->retired_resources, 1U);
    gate.open();
    ASSERT_TRUE(store.try_wait(wrapped).has_value());
    const auto occupancy_11 = store.try_statistics();
    ASSERT_TRUE(occupancy_11.has_value());
    EXPECT_EQ(occupancy_11.value_if()->staging_bytes, 0U);
    const auto occupancy_12 = store.try_statistics();
    ASSERT_TRUE(occupancy_12.has_value());
    EXPECT_EQ(occupancy_12.value_if()->retired_resources, 0U);
    const auto readback_3 = store.try_readback(second);
    ASSERT_TRUE(readback_3.has_value());
    EXPECT_EQ(*readback_3.value_if(), b);
    const auto queued_3 = store.try_upload(first, b);
    ASSERT_TRUE(queued_3.has_value());
    ASSERT_TRUE(store.try_wait(*queued_3.value_if()).has_value());
    const auto readback_4 = store.try_readback(first);
    ASSERT_TRUE(readback_4.has_value());
    EXPECT_EQ(*readback_4.value_if(), b);
    const auto occupancy_13 = store.try_statistics();
    ASSERT_TRUE(occupancy_13.has_value());
    EXPECT_EQ(occupancy_13.value_if()->staging_allocations, 1U);
}

/// @brief Overflow rejects the entire batch before ring allocation and preserves retry admission.
TEST_F(resource_test, oversized_batch_does_not_consume_staging_or_a_transfer_slot)
{
    resource_store store{graphics, {2, 1, 1, 131072, 7}};
    const auto first_result = store.try_create_buffer({4});
    ASSERT_TRUE(first_result.has_value());
    const auto first = *first_result.value_if();
    const auto second_result = store.try_create_buffer({4});
    ASSERT_TRUE(second_result.has_value());
    const auto second = *second_result.value_if();
    const std::vector<std::byte> bytes(4, std::byte{9});
    const std::array requests{resource_upload{first, bytes}, resource_upload{second, bytes}};
    EXPECT_EQ(error_of(store.try_upload(requests)), resource_errc::staging_budget);
    const auto occupancy_14 = store.try_statistics();
    ASSERT_TRUE(occupancy_14.has_value());
    EXPECT_EQ(occupancy_14.value_if()->pending_transfers, 0U);
    const auto occupancy_15 = store.try_statistics();
    ASSERT_TRUE(occupancy_15.has_value());
    EXPECT_EQ(occupancy_15.value_if()->staging_allocations, 0U);
    const auto initialized_6 = store.try_ready(first);
    ASSERT_TRUE(initialized_6.has_value());
    EXPECT_FALSE(*initialized_6.value_if());
    const auto queued_4 = store.try_upload(second, bytes);
    ASSERT_TRUE(queued_4.has_value());
    ASSERT_TRUE(store.try_wait(*queued_4.value_if()).has_value());
    const auto readback_5 = store.try_readback(second);
    ASSERT_TRUE(readback_5.has_value());
    EXPECT_EQ(*readback_5.value_if(), bytes);
}
} // namespace atlas::renderer::tests
