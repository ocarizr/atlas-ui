/** @file @brief Partial fence reclamation and aligned multi-mip batch snapshots. */
#include "checked_error.hpp"
#include "resource_test_support.hpp"

namespace atlas::renderer::tests
{
/// @brief Completing an earlier fence reclaims only its range while later copies stay blocked.
TEST_F(resource_test, upload_ring_reclaims_only_completed_prefix_ranges)
{
    resource_store store{graphics, {3, 1, 4, 196608, 12}};
    const auto first_result = store.try_create_buffer({4});
    ASSERT_TRUE(first_result.has_value());
    const auto first = *first_result.value_if();
    const auto second_result = store.try_create_buffer({4});
    ASSERT_TRUE(second_result.has_value());
    const auto second = *second_result.value_if();
    const auto third_result = store.try_create_buffer({4});
    ASSERT_TRUE(third_result.has_value());
    const auto third = *third_result.value_if();
    const std::vector<std::byte> a(4, std::byte{1}), b(4, std::byte{2});
    gpu_gate prefix{graphics};
    ASSERT_TRUE(prefix.ready());
    const auto earlier_result = store.try_upload(first, a);
    ASSERT_TRUE(earlier_result.has_value());
    const auto earlier = *earlier_result.value_if();
    gpu_gate suffix{graphics};
    ASSERT_TRUE(suffix.ready());
    const auto later_result = store.try_upload(second, b);
    ASSERT_TRUE(later_result.has_value());
    const auto later = *later_result.value_if();
    prefix.open();
    ASSERT_TRUE(store.try_wait(earlier).has_value());
    const auto occupancy = store.try_statistics();
    ASSERT_TRUE(occupancy.has_value());
    EXPECT_EQ(occupancy.value_if()->staging_bytes, 4U);
    const auto progress = store.try_completed(later);
    ASSERT_TRUE(progress.has_value());
    EXPECT_FALSE(*progress.value_if());
    ASSERT_TRUE(store.try_upload(first, b).has_value());
    const auto wrapped_result = store.try_upload(third, a);
    ASSERT_TRUE(wrapped_result.has_value());
    const auto wrapped = *wrapped_result.value_if();
    EXPECT_EQ(error_of(store.try_upload(second, a)), resource_errc::staging_budget);
    suffix.open();
    ASSERT_TRUE(store.try_wait(wrapped).has_value());
    const auto readback = store.try_readback(first);
    ASSERT_TRUE(readback.has_value());
    EXPECT_EQ(*readback.value_if(), b);
    const auto readback_2 = store.try_readback(second);
    ASSERT_TRUE(readback_2.has_value());
    EXPECT_EQ(*readback_2.value_if(), b);
    const auto readback_3 = store.try_readback(third);
    ASSERT_TRUE(readback_3.has_value());
    EXPECT_EQ(*readback_3.value_if(), a);
    const auto occupancy_2 = store.try_statistics();
    ASSERT_TRUE(occupancy_2.has_value());
    EXPECT_EQ(occupancy_2.value_if()->staging_allocations, 1U);
}

/// @brief Buffer offsets, odd texture pitches and mip placements share one retained ring range.
TEST_F(resource_test, upload_batch_preserves_multiple_aligned_mip_chains)
{
    resource_store store{graphics, {3, 1, 2, 196608, 8192}};
    const auto buffer_result = store.try_create_buffer({3});
    ASSERT_TRUE(buffer_result.has_value());
    const auto buffer = *buffer_result.value_if();
    const texture_description description{7, 3, texture_role::sampled, texture_format::r8_unorm, 3};
    const auto first_result = store.try_create_texture(description);
    ASSERT_TRUE(first_result.has_value());
    const auto first = *first_result.value_if();
    const auto second_result = store.try_create_texture(description);
    ASSERT_TRUE(second_result.has_value());
    const auto second = *second_result.value_if();
    const std::vector<std::byte> a(25, std::byte{0x31}), b(25, std::byte{0x62});
    const std::array requests{resource_upload{buffer, std::span{a}.first(3)},
                              resource_upload{first, a}, resource_upload{second, b}};
    const auto queued = store.try_upload(requests);
    ASSERT_TRUE(queued.has_value());
    ASSERT_TRUE(store.try_wait(*queued.value_if()).has_value());
    const auto readback_4 = store.try_readback(buffer);
    ASSERT_TRUE(readback_4.has_value());
    EXPECT_EQ(*readback_4.value_if(), std::vector<std::byte>(3, std::byte{0x31}));
    constexpr std::array<std::size_t, 3> sizes{21, 3, 1};
    for (std::uint16_t mip = 0; mip < description.mip_levels; ++mip)
    {
        const auto readback_5 = store.try_readback(first, mip);
        ASSERT_TRUE(readback_5.has_value());
        EXPECT_EQ(*readback_5.value_if(), std::vector<std::byte>(sizes[mip], a.front()));
        const auto readback_6 = store.try_readback(second, mip);
        ASSERT_TRUE(readback_6.has_value());
        EXPECT_EQ(*readback_6.value_if(), std::vector<std::byte>(sizes[mip], b.front()));
    }
}

/// @brief Invalid targets later in a batch cannot publish or allocate an earlier valid upload.
TEST_F(resource_test, upload_batch_rejects_foreign_stale_and_depth_targets_atomically)
{
    const auto valid_result = resources.try_create_buffer({4});
    ASSERT_TRUE(valid_result.has_value());
    const auto valid = *valid_result.value_if();
    const auto retired_result = resources.try_create_buffer({4});
    ASSERT_TRUE(retired_result.has_value());
    const auto retired = *retired_result.value_if();
    ASSERT_TRUE(resources.try_release(retired).has_value());
    const auto depth_result = resources.try_create_texture({1, 1, texture_role::depth_target});
    ASSERT_TRUE(depth_result.has_value());
    const auto depth = *depth_result.value_if();
    resource_store foreign{graphics};
    const auto other_result = foreign.try_create_buffer({4});
    ASSERT_TRUE(other_result.has_value());
    const auto other = *other_result.value_if();
    const std::vector<std::byte> bytes(4, std::byte{3});
    const std::array invalid{resource_upload{retired, bytes}, resource_upload{other, bytes},
                             resource_upload{depth, bytes}};
    for (const auto& request : invalid)
    {
        const std::array batch{resource_upload{valid, bytes}, request};
        EXPECT_EQ(error_of(resources.try_upload(batch)),
                  std::holds_alternative<texture_handle>(request.destination)
                      ? resource_errc::invalid_role
                      : resource_errc::invalid_handle);
        const auto initialized = resources.try_ready(valid);
        ASSERT_TRUE(initialized.has_value());
        EXPECT_FALSE(*initialized.value_if());
        const auto scheduled = resources.try_state(valid);
        ASSERT_TRUE(scheduled.has_value());
        EXPECT_EQ(*scheduled.value_if(), resource_state::copy_destination);
        const auto occupancy_3 = resources.try_statistics();
        ASSERT_TRUE(occupancy_3.has_value());
        EXPECT_EQ(occupancy_3.value_if()->staging_allocations, 0U);
        const auto occupancy_4 = resources.try_statistics();
        ASSERT_TRUE(occupancy_4.has_value());
        EXPECT_EQ(occupancy_4.value_if()->upload_submissions, 0U);
    }
}
} // namespace atlas::renderer::tests
