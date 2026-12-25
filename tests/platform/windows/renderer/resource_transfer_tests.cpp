/** @file @brief Exact WARP roundtrips, row pitch and explicit resource-state transitions. */
#include "checked_error.hpp"
#include "resource_test_support.hpp"
#include <future>
#include <numeric>

namespace atlas::renderer::tests
{
/// @brief Upload snapshots caller data and restores scheduled state after diagnostic copies.
TEST_F(resource_test, buffer_roundtrip_and_reupload_preserve_exact_bytes)
{
    const auto buffer_result = resources.try_create_buffer({257});
    ASSERT_TRUE(buffer_result.has_value());
    const auto buffer = *buffer_result.value_if();
    const auto initialized = resources.try_ready(buffer);
    ASSERT_TRUE(initialized.has_value());
    EXPECT_FALSE(*initialized.value_if());
    EXPECT_EQ(error_of(resources.try_readback(buffer)), resource_errc::uninitialized);
    std::vector<std::byte> input(257, std::byte{0x4a});
    EXPECT_EQ(error_of(resources.try_upload(buffer, std::span{input}.first(256))),
              resource_errc::invalid_payload);
    const auto token_result = resources.try_upload(buffer, input);
    ASSERT_TRUE(token_result.has_value());
    const auto token = *token_result.value_if();
    std::fill(input.begin(), input.end(), std::byte{0x7b});
    ASSERT_TRUE(resources.try_wait(token).has_value());
    const auto initialized_2 = resources.try_ready(buffer);
    ASSERT_TRUE(initialized_2.has_value());
    EXPECT_TRUE(*initialized_2.value_if());
    const auto readback = resources.try_readback(buffer);
    ASSERT_TRUE(readback.has_value());
    EXPECT_EQ(*readback.value_if(), std::vector<std::byte>(257, std::byte{0x4a}));
    const auto queued = resources.try_transition(buffer, resource_state::copy_source);
    ASSERT_TRUE(queued.has_value());
    ASSERT_TRUE(resources.try_wait(*queued.value_if()).has_value());
    const auto scheduled = resources.try_state(buffer);
    ASSERT_TRUE(scheduled.has_value());
    EXPECT_EQ(*scheduled.value_if(), resource_state::copy_source);
    const auto queued_2 = resources.try_upload(buffer, input);
    ASSERT_TRUE(queued_2.has_value());
    ASSERT_TRUE(resources.try_wait(*queued_2.value_if()).has_value());
    const auto scheduled_2 = resources.try_state(buffer);
    ASSERT_TRUE(scheduled_2.has_value());
    EXPECT_EQ(*scheduled_2.value_if(), resource_state::shader_read);
    const auto readback_2 = resources.try_readback(buffer);
    ASSERT_TRUE(readback_2.has_value());
    EXPECT_EQ(*readback_2.value_if(), input);
}

/// @brief Non-aligned RGBA rows cross native 256-byte pitch boundaries without changing texels.
TEST_F(resource_test, texture_roundtrip_handles_row_pitch)
{
    const auto texture_result = resources.try_create_texture({67, 3});
    ASSERT_TRUE(texture_result.has_value());
    const auto texture = *texture_result.value_if();
    const auto view_result = resources.try_create_view(texture);
    ASSERT_TRUE(view_result.has_value());
    const auto view = *view_result.value_if();
    std::vector<std::byte> rgba(std::size_t{67} * 3 * 4);
    for (std::size_t index = 0; index < rgba.size(); ++index)
    {
        rgba[index] = static_cast<std::byte>(index % 251);
    }

    const auto uploaded_result = resources.try_upload(texture, rgba);
    ASSERT_TRUE(uploaded_result.has_value());
    const auto uploaded = *uploaded_result.value_if();
    ASSERT_TRUE(resources.try_wait(uploaded).has_value());
    const auto progress = resources.try_completed(uploaded);
    ASSERT_TRUE(progress.has_value());
    EXPECT_TRUE(*progress.value_if());
    const auto initialized_3 = resources.try_ready(texture);
    ASSERT_TRUE(initialized_3.has_value());
    EXPECT_TRUE(*initialized_3.value_if());
    const auto queued_3 = resources.try_transition(texture, resource_state::copy_source);
    ASSERT_TRUE(queued_3.has_value());
    ASSERT_TRUE(resources.try_wait(*queued_3.value_if()).has_value());
    const auto readback_3 = resources.try_readback(texture);
    ASSERT_TRUE(readback_3.has_value());
    EXPECT_EQ(*readback_3.value_if(), rgba);
    const auto scheduled_3 = resources.try_state(texture);
    ASSERT_TRUE(scheduled_3.has_value());
    EXPECT_EQ(*scheduled_3.value_if(), resource_state::copy_source);
    ASSERT_TRUE(resources.try_mark_used(view, uploaded).has_value());
}

/// @brief Registry operations reject foreign threads before touching native objects.
TEST_F(resource_test, enforces_coordinator_and_foreign_token_provenance)
{
    const auto buffer_result = resources.try_create_buffer({4});
    ASSERT_TRUE(buffer_result.has_value());
    const auto buffer = *buffer_result.value_if();
    EXPECT_EQ(error_of(resources.try_wait({9999, 1})), resource_errc::invalid_token);
    auto task = std::async(
        std::launch::async,
        [this, buffer]
        {
            EXPECT_EQ(error_of(resources.try_state(buffer)), resource_errc::wrong_thread);
            EXPECT_EQ(error_of(resources.try_collect()), resource_errc::wrong_thread);
        });
    task.get();
}
} // namespace atlas::renderer::tests
