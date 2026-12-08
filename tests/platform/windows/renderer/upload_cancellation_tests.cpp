/** @file @brief Deterministic cancellation arriving during CPU batch preparation. */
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
    const auto buffer = store.create_buffer({4});
    const std::vector<std::byte> bytes(4, std::byte{0x59});
    const std::array requests{resource_upload{buffer, bytes}};
    memory->arm(cancellation);
    EXPECT_THROW(store.upload(requests, cancellation.get_token()), std::runtime_error);
    EXPECT_TRUE(cancellation.stop_requested());
    EXPECT_EQ(store.statistics().upload_submissions, 0U);
    EXPECT_EQ(store.statistics().staging_allocations, 0U);
    EXPECT_EQ(store.statistics().pending_transfers, 0U);
    EXPECT_FALSE(store.ready(buffer));
    EXPECT_EQ(store.state(buffer), resource_state::copy_destination);
    store.wait(store.upload(requests));
    EXPECT_EQ(store.readback(buffer), bytes);
    EXPECT_EQ(graphics.debug_error_count(), 0U);
}
} // namespace atlas::renderer::tests
