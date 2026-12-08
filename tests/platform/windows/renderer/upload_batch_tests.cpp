/** @file @brief Atomic upload admission, ring reuse and fence-protected lifetime. */
#include "resource_test_support.hpp"
#include <stop_token>

namespace atlas::renderer::tests
{
/// @brief One batch copies all caller payloads and protects both kinds with one fence.
TEST_F(resource_test, upload_batch_snapshots_mixed_resources_with_one_fence)
{
    const auto buffer = resources.create_buffer({17});
    const auto texture = resources.create_texture({3, 2});
    std::vector<std::byte> bytes(17, std::byte{0x37});
    std::vector<std::byte> pixels(24, std::byte{0x51});
    const std::array requests{resource_upload{buffer, bytes}, resource_upload{texture, pixels}};
    gpu_gate gate{graphics};
    const auto token = resources.upload(requests);
    EXPECT_EQ(resources.statistics().pending_transfers, 1U);
    EXPECT_EQ(resources.statistics().upload_submissions, 1U);
    EXPECT_EQ(resources.statistics().staging_allocations, 1U);
    EXPECT_FALSE(resources.ready(buffer));
    EXPECT_FALSE(resources.ready(texture));
    std::fill(bytes.begin(), bytes.end(), std::byte{0});
    std::fill(pixels.begin(), pixels.end(), std::byte{0});
    gate.open();
    resources.wait(token);
    EXPECT_EQ(resources.readback(buffer), std::vector<std::byte>(17, std::byte{0x37}));
    EXPECT_EQ(resources.readback(texture), std::vector<std::byte>(24, std::byte{0x51}));
}

/// @brief Invalid later entries and cancellation leave earlier targets uninitialized.
TEST_F(resource_test, rejected_or_cancelled_batches_publish_no_partial_uploads)
{
    const auto first = resources.create_buffer({4});
    const auto second = resources.create_buffer({4});
    const std::array bytes{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
    const std::array invalid{resource_upload{first, bytes},
                             resource_upload{second, std::span{bytes}.first(3)}};
    EXPECT_THROW(resources.upload(invalid), std::invalid_argument);
    const std::array duplicate{resource_upload{first, bytes}, resource_upload{first, bytes}};
    EXPECT_THROW(resources.upload(duplicate), std::invalid_argument);
    EXPECT_THROW(resources.upload(std::span<const resource_upload>{}), std::invalid_argument);
    const std::array valid{resource_upload{first, bytes}, resource_upload{second, bytes}};
    std::stop_source cancellation;
    cancellation.request_stop();
    EXPECT_THROW(resources.upload(valid, cancellation.get_token()), std::runtime_error);
    EXPECT_EQ(resources.statistics().pending_transfers, 0U);
    EXPECT_EQ(resources.statistics().staging_bytes, 0U);
    EXPECT_EQ(resources.statistics().staging_allocations, 0U);
    EXPECT_EQ(resources.statistics().upload_submissions, 0U);
    EXPECT_EQ(resources.state(first), resource_state::copy_destination);
    EXPECT_FALSE(resources.ready(first));
    resources.wait(resources.upload(valid));
    EXPECT_TRUE(resources.ready(first));
    EXPECT_TRUE(resources.ready(second));
}

/// @brief Reclaimed tail space wraps while queued destinations and ranges stay protected.
TEST_F(resource_test, upload_ring_wraps_without_overwriting_an_inflight_range)
{
    resource_store store{graphics, {3, 1, 3, 196608, 16}};
    const auto first = store.create_buffer({8});
    const auto second = store.create_buffer({8});
    const auto third = store.create_buffer({8});
    const std::vector<std::byte> a(8, std::byte{0x31}), b(8, std::byte{0x52});
    store.wait(store.upload(first, a)); // First half is reclaimed, cursor stays at eight.
    gpu_gate gate{graphics};
    const auto protected_token = store.upload(second, b);
    const auto wrapped = store.upload(third, a);
    EXPECT_THROW(store.upload(first, b), std::length_error);
    EXPECT_EQ(store.statistics().staging_bytes, 16U);
    EXPECT_EQ(store.statistics().staging_allocations, 1U);
    EXPECT_FALSE(store.completed(protected_token));
    store.release(third);
    store.collect();
    EXPECT_EQ(store.statistics().retired_resources, 1U);
    gate.open();
    store.wait(wrapped);
    EXPECT_EQ(store.statistics().staging_bytes, 0U);
    EXPECT_EQ(store.statistics().retired_resources, 0U);
    EXPECT_EQ(store.readback(second), b);
    store.wait(store.upload(first, b));
    EXPECT_EQ(store.readback(first), b);
    EXPECT_EQ(store.statistics().staging_allocations, 1U);
}

/// @brief Overflow rejects the entire batch before ring allocation and preserves retry admission.
TEST_F(resource_test, oversized_batch_does_not_consume_staging_or_a_transfer_slot)
{
    resource_store store{graphics, {2, 1, 1, 131072, 7}};
    const auto first = store.create_buffer({4});
    const auto second = store.create_buffer({4});
    const std::vector<std::byte> bytes(4, std::byte{9});
    const std::array requests{resource_upload{first, bytes}, resource_upload{second, bytes}};
    EXPECT_THROW(store.upload(requests), std::length_error);
    EXPECT_EQ(store.statistics().pending_transfers, 0U);
    EXPECT_EQ(store.statistics().staging_allocations, 0U);
    EXPECT_FALSE(store.ready(first));
    store.wait(store.upload(second, bytes));
    EXPECT_EQ(store.readback(second), bytes);
}
} // namespace atlas::renderer::tests
