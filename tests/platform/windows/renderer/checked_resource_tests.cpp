/** @file @brief Checked resource construction, upload refusal and retirement. */
#include "resource_test_support.hpp"
#include <algorithm>
#include <thread>

namespace atlas::renderer::tests
{
/// @brief Reject cross-thread graphics queries before inspecting the native message queue.
TEST_F(resource_test, checked_adapter_and_debug_queries_require_the_device_owner)
{
    const auto selected = graphics.try_info();
    ASSERT_NE(selected.value_if(), nullptr);
    EXPECT_FALSE(selected.value_if()->adapter_name.empty());
    const auto count = graphics.try_debug_error_count();
    ASSERT_NE(count.value_if(), nullptr);
    EXPECT_EQ(*count.value_if(), 0U);
    std::thread worker(
        [&]
        {
            const auto info = graphics.try_info();
            ASSERT_NE(info.error_if(), nullptr);
            EXPECT_EQ(*info.error_if(), device_errc::wrong_owner);
            const auto validation = graphics.try_debug_error_count();
            ASSERT_NE(validation.error_if(), nullptr);
            EXPECT_EQ(*validation.error_if(), device_errc::wrong_owner);
        });
    worker.join();
}

/// @brief Reject foreign lifetime fences and wrong-thread capacity observations.
TEST_F(resource_test, checked_lifetime_fences_never_admit_unknown_work)
{
    const auto buffer = resources.try_create_buffer({4});
    ASSERT_TRUE(buffer.has_value());
    const completion_token foreign{0, 1};
    const auto observed = resources.try_completed(foreign);
    ASSERT_NE(observed.error_if(), nullptr);
    EXPECT_EQ(*observed.error_if(), resource_errc::invalid_token);
    const auto marked = resources.try_mark_used(*buffer.value_if(), foreign);
    ASSERT_NE(marked.error_if(), nullptr);
    EXPECT_EQ(*marked.error_if(), resource_errc::invalid_token);
    std::thread worker(
        [&]
        {
            const auto state = resources.try_statistics();
            ASSERT_NE(state.error_if(), nullptr);
            EXPECT_EQ(*state.error_if(), resource_errc::wrong_thread);
            const auto collected = resources.try_collect(completion_token{});
            ASSERT_NE(collected.error_if(), nullptr);
            EXPECT_EQ(*collected.error_if(), collection_errc::wrong_thread);
        });
    worker.join();
    ASSERT_TRUE(resources.try_release(*buffer.value_if()).has_value());
    ASSERT_TRUE(resources.try_collect().has_value());
    const auto final_state = resources.try_statistics();
    ASSERT_TRUE(final_state.has_value());
    EXPECT_EQ(final_state.value_if()->allocation_bytes, 0U);
}

/// @brief Failed allocation or invalid upload does not consume an additional slot or queue fence.
TEST_F(resource_test, checked_upload_keeps_admission_atomic)
{
    const auto invalid = resources.try_create_texture({0, 1});
    ASSERT_NE(invalid.error_if(), nullptr);
    EXPECT_EQ(*invalid.error_if(), resource_errc::invalid_description);
    const auto occupancy = resources.try_statistics();
    ASSERT_TRUE(occupancy.has_value());
    EXPECT_EQ(occupancy.value_if()->live_resources, 0U);

    const auto created = resources.try_create_texture({2, 2});
    ASSERT_TRUE(created.has_value());
    const auto texture = *created.value_if();
    const auto view = resources.try_create_view(texture);
    ASSERT_TRUE(view.has_value());
    const std::array<std::byte, 16> pixels{std::byte{0x3a}};
    const auto short_read = resources.try_upload(texture, std::span{pixels}.first(15));
    ASSERT_NE(short_read.error_if(), nullptr);
    EXPECT_EQ(*short_read.error_if(), resource_errc::invalid_payload);
    const std::array duplicate{resource_upload{texture, pixels}, resource_upload{texture, pixels}};
    const auto repeated = resources.try_upload(duplicate);
    ASSERT_NE(repeated.error_if(), nullptr);
    EXPECT_EQ(*repeated.error_if(), resource_errc::duplicate_target);
    std::stop_source cancelled;
    cancelled.request_stop();
    const auto refused = resources.try_upload(duplicate, cancelled.get_token());
    ASSERT_NE(refused.error_if(), nullptr);
    EXPECT_EQ(*refused.error_if(), resource_errc::cancelled);
    const auto occupancy_2 = resources.try_statistics();
    ASSERT_TRUE(occupancy_2.has_value());
    EXPECT_EQ(occupancy_2.value_if()->upload_submissions, 0U);
    const auto initialized = resources.try_ready(texture);
    ASSERT_TRUE(initialized.has_value());
    EXPECT_FALSE(*initialized.value_if());

    const auto sent = resources.try_upload(texture, pixels);
    ASSERT_TRUE(sent.has_value());
    ASSERT_TRUE(resources.try_wait(*sent.value_if()).has_value());
    const auto ready = resources.try_ready(texture);
    ASSERT_NE(ready.value_if(), nullptr);
    EXPECT_TRUE(*ready.value_if());
    const auto read = resources.try_readback(texture);
    ASSERT_NE(read.value_if(), nullptr);
    EXPECT_TRUE(std::ranges::equal(*read.value_if(), pixels));

    const auto foreign = resources.try_release(texture, {0, 17});
    ASSERT_NE(foreign.error_if(), nullptr);
    EXPECT_EQ(*foreign.error_if(), resource_errc::invalid_token);
    EXPECT_TRUE(resources.try_state(texture).has_value());
    EXPECT_TRUE(resources.try_release(*view.value_if()).has_value());
    EXPECT_TRUE(resources.try_release(texture).has_value());
    EXPECT_TRUE(resources.try_collect().has_value());
    const auto retired = resources.try_state(texture);
    ASSERT_NE(retired.error_if(), nullptr);
    EXPECT_EQ(*retired.error_if(), resource_errc::invalid_handle);
    const auto occupancy_3 = resources.try_statistics();
    ASSERT_TRUE(occupancy_3.has_value());
    EXPECT_EQ(occupancy_3.value_if()->allocation_bytes, 0U);
}

/// @brief Reject invalid limits before device allocation and honor one-slot budgets.
TEST_F(resource_test, checked_registry_rejects_invalid_limits_and_overflow)
{
    auto invalid = resource_store::try_create(graphics, {0});
    ASSERT_NE(invalid.error_if(), nullptr);
    EXPECT_EQ(*invalid.error_if(), resource_errc::invalid_description);
    auto created = resource_store::try_create(graphics, {1});
    ASSERT_NE(created.value_if(), nullptr);
    auto& store = **created.value_if();
    const auto buffer = store.try_create_buffer({4});
    ASSERT_NE(buffer.value_if(), nullptr);
    const auto second = store.try_create_texture({1, 1});
    ASSERT_NE(second.error_if(), nullptr);
    EXPECT_EQ(*second.error_if(), resource_errc::capacity_exceeded);
    const auto uninitialized = store.try_readback(*buffer.value_if());
    ASSERT_NE(uninitialized.error_if(), nullptr);
    EXPECT_EQ(*uninitialized.error_if(), resource_errc::uninitialized);
    const std::array<std::byte, 4> data{};
    const auto sent = store.try_upload(*buffer.value_if(), data);
    ASSERT_NE(sent.value_if(), nullptr);
    EXPECT_TRUE(store.try_wait(*sent.value_if()).has_value());
    const auto observed = store.try_readback(*buffer.value_if());
    ASSERT_NE(observed.value_if(), nullptr);
    EXPECT_TRUE(std::ranges::equal(*observed.value_if(), data));
}
} // namespace atlas::renderer::tests
