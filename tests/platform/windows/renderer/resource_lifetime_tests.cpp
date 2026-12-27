/** @file @brief Retired slots and staging remain unavailable until controlled GPU completion. */
#include "checked_error.hpp"
#include "resource_test_support.hpp"

namespace atlas::renderer::tests
{
/// @brief Releasing a handle never permits reuse while queued transfers still reference it.
TEST_F(resource_test, fences_resource_reuse_and_invalidates_stale_handles)
{
    resource_store store{graphics, {1, 1, 1, 65536, 1024}};
    gpu_gate gate{graphics};
    ASSERT_TRUE(gate.ready());
    const auto original_result = store.try_create_buffer({4});
    ASSERT_TRUE(original_result.has_value());
    const auto original = *original_result.value_if();
    const std::array data{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
    const auto token_result = store.try_upload(original, data);
    ASSERT_TRUE(token_result.has_value());
    const auto token = *token_result.value_if();
    const auto initialized = store.try_ready(original);
    ASSERT_TRUE(initialized.has_value());
    EXPECT_FALSE(*initialized.value_if());
    ASSERT_TRUE(store.try_release(original).has_value());
    ASSERT_TRUE(store.try_collect().has_value());
    EXPECT_EQ(error_of(store.try_state(original)), resource_errc::invalid_handle);
    EXPECT_EQ(error_of(store.try_create_buffer({4})), resource_errc::capacity_exceeded);
    const auto occupancy = store.try_statistics();
    ASSERT_TRUE(occupancy.has_value());
    EXPECT_EQ(occupancy.value_if()->retired_resources, 1U);
    const auto occupancy_2 = store.try_statistics();
    ASSERT_TRUE(occupancy_2.has_value());
    EXPECT_EQ(occupancy_2.value_if()->staging_bytes, 4U);
    gate.open();
    ASSERT_TRUE(store.try_wait(token).has_value());
    const auto occupancy_3 = store.try_statistics();
    ASSERT_TRUE(occupancy_3.has_value());
    EXPECT_EQ(occupancy_3.value_if()->allocation_bytes, 0U);
    const auto occupancy_4 = store.try_statistics();
    ASSERT_TRUE(occupancy_4.has_value());
    EXPECT_EQ(occupancy_4.value_if()->staging_bytes, 0U);
    const auto reused_result = store.try_create_buffer({4});
    ASSERT_TRUE(reused_result.has_value());
    const auto reused = *reused_result.value_if();
    EXPECT_EQ(reused.index, original.index);
    EXPECT_NE(reused.generation, original.generation);
    EXPECT_EQ(error_of(store.try_upload(original, data)), resource_errc::invalid_handle);
}

/// @brief Live and retired views keep their parent texture allocation and slots pinned.
TEST_F(resource_test, descriptors_retain_texture_until_their_last_use_completes)
{
    resource_store store{graphics, {1, 1, 1, 65536, 1024}};
    gpu_gate gate{graphics};
    ASSERT_TRUE(gate.ready());
    const auto texture_result = store.try_create_texture({1, 1});
    ASSERT_TRUE(texture_result.has_value());
    const auto texture = *texture_result.value_if();
    const auto view_result = store.try_create_view(texture);
    ASSERT_TRUE(view_result.has_value());
    const auto view = *view_result.value_if();
    const std::array pixel{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{255}};
    const auto token_result = store.try_upload(texture, pixel);
    ASSERT_TRUE(token_result.has_value());
    const auto token = *token_result.value_if();
    ASSERT_TRUE(store.try_mark_used(view, token).has_value());
    ASSERT_TRUE(store.try_release(texture).has_value());
    ASSERT_TRUE(store.try_collect().has_value());
    EXPECT_EQ(error_of(store.try_create_texture({1, 1})), resource_errc::capacity_exceeded);
    EXPECT_EQ(error_of(store.try_create_view(texture)), resource_errc::invalid_handle);
    ASSERT_TRUE(store.try_release(view).has_value());
    const auto foreign = store.try_collect({0, token.value});
    ASSERT_NE(foreign.error_if(), nullptr);
    EXPECT_EQ(*foreign.error_if(), collection_errc::invalid_token);
    const auto pending = store.try_collect(token);
    ASSERT_NE(pending.error_if(), nullptr);
    EXPECT_EQ(*pending.error_if(), collection_errc::pending);
    ASSERT_TRUE(store.try_collect().has_value());
    const auto occupancy_5 = store.try_statistics();
    ASSERT_TRUE(occupancy_5.has_value());
    EXPECT_EQ(occupancy_5.value_if()->retired_resources, 1U);
    const auto occupancy_6 = store.try_statistics();
    ASSERT_TRUE(occupancy_6.has_value());
    EXPECT_EQ(occupancy_6.value_if()->staging_bytes, pixel.size());
    const auto occupancy_7 = store.try_statistics();
    ASSERT_TRUE(occupancy_7.has_value());
    EXPECT_EQ(occupancy_7.value_if()->retired_descriptors, 1U);
    gate.open();
    ASSERT_TRUE(store.try_wait(token).has_value());
    EXPECT_TRUE(store.try_collect(token).has_value());
    const auto occupancy_8 = store.try_statistics();
    ASSERT_TRUE(occupancy_8.has_value());
    EXPECT_EQ(occupancy_8.value_if()->retired_resources, 0U);
    const auto occupancy_9 = store.try_statistics();
    ASSERT_TRUE(occupancy_9.has_value());
    EXPECT_EQ(occupancy_9.value_if()->retired_descriptors, 0U);
    const auto replacement_result = store.try_create_texture({1, 1});
    ASSERT_TRUE(replacement_result.has_value());
    const auto replacement = *replacement_result.value_if();
    const auto next_view_result = store.try_create_view(replacement);
    ASSERT_TRUE(next_view_result.has_value());
    const auto next_view = *next_view_result.value_if();
    EXPECT_NE(view.generation, next_view.generation);
    EXPECT_EQ(error_of(store.try_mark_used(view, token)), resource_errc::invalid_handle);
}

/// @brief In-flight staging and transfer quotas fail without admitting another command batch.
TEST_F(resource_test, bounds_pending_uploads_and_reclaims_recording_slots)
{
    resource_store store{graphics, {2, 1, 1, 131072, 8}};
    gpu_gate gate{graphics};
    ASSERT_TRUE(gate.ready());
    const auto first_result = store.try_create_buffer({4});
    ASSERT_TRUE(first_result.has_value());
    const auto first = *first_result.value_if();
    const auto second_result = store.try_create_buffer({4});
    ASSERT_TRUE(second_result.has_value());
    const auto second = *second_result.value_if();
    const std::array data{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
    const auto token_result = store.try_upload(first, data);
    ASSERT_TRUE(token_result.has_value());
    const auto token = *token_result.value_if();
    EXPECT_EQ(error_of(store.try_upload(second, data)), resource_errc::capacity_exceeded);
    const auto occupancy_10 = store.try_statistics();
    ASSERT_TRUE(occupancy_10.has_value());
    EXPECT_EQ(occupancy_10.value_if()->pending_transfers, 1U);
    gate.open();
    ASSERT_TRUE(store.try_wait(token).has_value());
    const auto queued = store.try_upload(second, data);
    ASSERT_TRUE(queued.has_value());
    ASSERT_TRUE(store.try_wait(*queued.value_if()).has_value());
    const auto readback = store.try_readback(second);
    ASSERT_TRUE(readback.has_value());
    EXPECT_EQ(*readback.value_if(), std::vector<std::byte>(data.begin(), data.end()));
}

/// @brief Foreign identities and byte exhaustion cannot consume a slot or mutate an existing
/// resource.
TEST_F(resource_test, enforces_allocation_and_descriptor_budgets)
{
    resource_store store{graphics, {4, 1, 2, 65536, 1}};
    const auto buffer_result = store.try_create_buffer({4});
    ASSERT_TRUE(buffer_result.has_value());
    const auto buffer = *buffer_result.value_if();
    EXPECT_EQ(error_of(store.try_create_buffer({1})), resource_errc::allocation_budget);
    EXPECT_EQ(error_of(resources.try_state(buffer)), resource_errc::invalid_handle);
    const std::array data{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
    EXPECT_EQ(error_of(store.try_upload(buffer, data)), resource_errc::staging_budget);
    const auto initialized_2 = store.try_ready(buffer);
    ASSERT_TRUE(initialized_2.has_value());
    EXPECT_FALSE(*initialized_2.value_if());
    const auto occupancy_11 = store.try_statistics();
    ASSERT_TRUE(occupancy_11.has_value());
    EXPECT_EQ(occupancy_11.value_if()->pending_transfers, 0U);
    const auto occupancy_12 = store.try_statistics();
    ASSERT_TRUE(occupancy_12.has_value());
    EXPECT_EQ(occupancy_12.value_if()->live_resources, 1U);
    const auto texture_result = resources.try_create_texture({1, 1});
    ASSERT_TRUE(texture_result.has_value());
    const auto texture = *texture_result.value_if();
    ASSERT_TRUE(resources.try_create_view(texture).has_value());
    ASSERT_TRUE(resources.try_create_view(texture).has_value());
    EXPECT_EQ(error_of(resources.try_create_view(texture)), resource_errc::capacity_exceeded);
}
} // namespace atlas::renderer::tests
