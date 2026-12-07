/** @file @brief Partial fence reclamation and aligned multi-mip batch snapshots. */
#include "resource_test_support.hpp"

namespace atlas::renderer::tests
{
/// @brief Completing an earlier fence reclaims only its range while later copies stay blocked.
TEST_F(resource_test, upload_ring_reclaims_only_completed_prefix_ranges)
{
    resource_store store{graphics, {3, 1, 4, 196608, 12}};
    const auto first = store.create_buffer({4});
    const auto second = store.create_buffer({4});
    const auto third = store.create_buffer({4});
    const std::vector<std::byte> a(4, std::byte{1}), b(4, std::byte{2});
    gpu_gate prefix{graphics};
    const auto earlier = store.upload(first, a);
    gpu_gate suffix{graphics};
    const auto later = store.upload(second, b);
    prefix.open();
    store.wait(earlier);
    EXPECT_EQ(store.statistics().staging_bytes, 4U);
    EXPECT_FALSE(store.completed(later));
    store.upload(first, b);
    const auto wrapped = store.upload(third, a);
    EXPECT_THROW(store.upload(second, a), std::length_error);
    suffix.open();
    store.wait(wrapped);
    EXPECT_EQ(store.readback(first), b);
    EXPECT_EQ(store.readback(second), b);
    EXPECT_EQ(store.readback(third), a);
    EXPECT_EQ(store.statistics().staging_allocations, 1U);
}

/// @brief Buffer offsets, odd texture pitches and mip placements share one retained ring range.
TEST_F(resource_test, upload_batch_preserves_multiple_aligned_mip_chains)
{
    resource_store store{graphics, {3, 1, 2, 196608, 8192}};
    const auto buffer = store.create_buffer({3});
    const texture_description description{7, 3, texture_role::sampled, texture_format::r8_unorm, 3};
    const auto first = store.create_texture(description);
    const auto second = store.create_texture(description);
    const std::vector<std::byte> a(25, std::byte{0x31}), b(25, std::byte{0x62});
    const std::array requests{resource_upload{buffer, std::span{a}.first(3)},
                              resource_upload{first, a}, resource_upload{second, b}};
    store.wait(store.upload(requests));
    EXPECT_EQ(store.readback(buffer), std::vector<std::byte>(3, std::byte{0x31}));
    constexpr std::array<std::size_t, 3> sizes{21, 3, 1};
    for (std::uint16_t mip = 0; mip < description.mip_levels; ++mip)
    {
        EXPECT_EQ(store.readback(first, mip), std::vector<std::byte>(sizes[mip], a.front()));
        EXPECT_EQ(store.readback(second, mip), std::vector<std::byte>(sizes[mip], b.front()));
    }
}

/// @brief Invalid targets later in a batch cannot publish or allocate an earlier valid upload.
TEST_F(resource_test, upload_batch_rejects_foreign_stale_and_depth_targets_atomically)
{
    const auto valid = resources.create_buffer({4});
    const auto retired = resources.create_buffer({4});
    resources.release(retired);
    const auto depth = resources.create_texture({1, 1, texture_role::depth_target});
    resource_store foreign{graphics};
    const auto other = foreign.create_buffer({4});
    const std::vector<std::byte> bytes(4, std::byte{3});
    const std::array invalid{resource_upload{retired, bytes}, resource_upload{other, bytes},
                             resource_upload{depth, bytes}};
    for (const auto& request : invalid)
    {
        const std::array batch{resource_upload{valid, bytes}, request};
        EXPECT_THROW(resources.upload(batch), std::invalid_argument);
        EXPECT_FALSE(resources.ready(valid));
        EXPECT_EQ(resources.state(valid), resource_state::copy_destination);
        EXPECT_EQ(resources.statistics().staging_allocations, 0U);
        EXPECT_EQ(resources.statistics().upload_submissions, 0U);
    }
}
} // namespace atlas::renderer::tests
