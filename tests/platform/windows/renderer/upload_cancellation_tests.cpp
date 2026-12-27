/** @file @brief Deterministic cancellation arriving during CPU batch preparation. */
#include "checked_error.hpp"
#include "resource_test_support.hpp"

namespace atlas::renderer::tests
{
namespace
{
/// @brief Request cancellation at the next preparation allocation without scheduling a worker.
class cancelling_memory final : public std::pmr::memory_resource
{
  public:
    void arm(std::stop_source& source)
    {
        cancellation_ = &source;
    } ///< The next CPU allocation requests a stop once, then disarms itself.

  private:
    /// @brief Forward allocation after delivering any armed cancellation request.
    void* do_allocate(std::size_t bytes, std::size_t alignment) override
    {
        if (cancellation_)
        {
            cancellation_->request_stop();
            cancellation_ = nullptr;
        }

        return std::pmr::new_delete_resource()->allocate(bytes, alignment);
    }

    /// @brief Return memory to its original allocator.
    void do_deallocate(void* address, std::size_t bytes, std::size_t alignment) override
    {
        std::pmr::new_delete_resource()->deallocate(address, bytes, alignment);
    }

    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override
    {
        return this == &other;
    } ///< Each hook is a distinct allocator domain.

    std::stop_source* cancellation_ = nullptr; ///< Borrowed only until the next allocation.
};
} // namespace

/// @brief A stop arriving after initial validation cannot submit or reserve a live ring range.
TEST(upload_cancellation_tests, cancellation_during_preparation_leaves_store_reusable)
{
    std::stop_source cancellation;
    const auto memory = std::make_shared<cancelling_memory>();
    device graphics{{adapter_preference::software}, memory};
    resource_store store{graphics, {1, 1, 1, 65536, 16}};
    const auto buffer_result = store.try_create_buffer({4});
    ASSERT_TRUE(buffer_result.has_value());
    const auto buffer = *buffer_result.value_if();
    const std::vector<std::byte> bytes(4, std::byte{0x59});
    const std::array requests{resource_upload{buffer, bytes}};
    memory->arm(cancellation);
    EXPECT_EQ(error_of(store.try_upload(requests, cancellation.get_token())),
              resource_errc::cancelled);
    EXPECT_TRUE(cancellation.stop_requested());
    const auto occupancy = store.try_statistics();
    ASSERT_TRUE(occupancy.has_value());
    EXPECT_EQ(occupancy.value_if()->upload_submissions, 0U);
    const auto occupancy_2 = store.try_statistics();
    ASSERT_TRUE(occupancy_2.has_value());
    EXPECT_EQ(occupancy_2.value_if()->staging_allocations, 0U);
    const auto occupancy_3 = store.try_statistics();
    ASSERT_TRUE(occupancy_3.has_value());
    EXPECT_EQ(occupancy_3.value_if()->pending_transfers, 0U);
    const auto initialized = store.try_ready(buffer);
    ASSERT_TRUE(initialized.has_value());
    EXPECT_FALSE(*initialized.value_if());
    const auto scheduled = store.try_state(buffer);
    ASSERT_TRUE(scheduled.has_value());
    EXPECT_EQ(*scheduled.value_if(), resource_state::copy_destination);
    const auto queued = store.try_upload(requests);
    ASSERT_TRUE(queued.has_value());
    ASSERT_TRUE(store.try_wait(*queued.value_if()).has_value());
    const auto readback = store.try_readback(buffer);
    ASSERT_TRUE(readback.has_value());
    EXPECT_EQ(*readback.value_if(), bytes);
    const auto errors = graphics.try_debug_error_count();
    ASSERT_TRUE(errors.has_value());
    EXPECT_EQ(*errors.value_if(), 0U);
}
} // namespace atlas::renderer::tests
