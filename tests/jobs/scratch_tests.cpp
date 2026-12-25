/**
 * @file
 * @brief Behavioral coverage for scratch with isolated scenario ownership and cleanup.
 */

#include "job_system_fixture.hpp"

#include <atomic>
#include <memory>
#include <memory_resource>
#include <span>

namespace atlas::jobs::tests
{
/// @brief Scenario state for counting resource, isolated per test and released through RAII.
class counting_resource : public std::pmr::memory_resource
{
  public:
    /// @brief Scenario-owned live used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    std::atomic<std::size_t> live{0};

  private:
    /// @brief Allocate through the test upstream while observing the requested byte budget.
    void* do_allocate(std::size_t bytes, std::size_t alignment) override
    {
        auto* result = std::pmr::new_delete_resource()->allocate(bytes, alignment);
        ++live;
        return result;
    }

    /// @brief Release the test allocation and observe cleanup accounting.
    void do_deallocate(void* pointer, std::size_t bytes, std::size_t alignment) override
    {
        std::pmr::new_delete_resource()->deallocate(pointer, bytes, alignment);
        --live;
    }

    /// @brief Compare memory-resource identity; distinct resources are not interchangeable.
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override
    {
        return this == &other;
    }
};

/// @brief Verify parent scratch survives children and is released before completion.
TEST(scratch_tests, parent_scratch_survives_children_and_is_released_before_completion)
{
    counting_resource upstream;
    job_system_options options;
    options.worker_count = 1;
    options.scratch = {256, 1024, &upstream};
    job_system system{options};

    /// @brief Scenario state for input, isolated per test and released through RAII.
    struct input
    {
        /// @brief Scenario-owned values used to observe behavior and cleanup without sharing
        /// mutable state between tests.
        std::span<int> values;
        /// @brief Scenario-owned result used to observe behavior and cleanup without sharing
        /// mutable state between tests.
        std::shared_ptr<std::atomic<int>> result;
    };

    auto result = std::make_shared<std::atomic<int>>(0);
    auto root = system.dispatcher().run(
        "owner", input{{}, result},
        [](job_context& context, input& data)
        {
            auto* scratch = context.try_scratch();
            ASSERT_NE(scratch, nullptr);
            auto* first = static_cast<int*>(scratch->try_allocate(sizeof(int) * 16, alignof(int)));
            ASSERT_NE(first, nullptr);
            std::uninitialized_fill_n(first, 16, 21);
            data.values = std::span{first, 16U};
            /// @brief Scenario state for borrowed, isolated per test and
            /// released through RAII.
            struct borrowed
            {
                /// @brief Scenario-owned values used to observe behavior
                /// and cleanup without sharing mutable state between tests.
                std::span<int> values;
                /// @brief Scenario-owned result used to observe behavior
                /// and cleanup without sharing mutable state between tests.
                std::shared_ptr<std::atomic<int>> result;
            };
            context.spawn("borrower", borrowed{data.values, data.result},
                          [](job_context&, borrowed& child)
                          {
                              child.result->store(child.values.front() * 2);
                          });
        });
    EXPECT_TRUE(root.wait_result().has_value());
    EXPECT_EQ(result->load(), 42);
    EXPECT_EQ(upstream.live.load(), 0U);
    if (const auto observed = root.scratch_usage())
    {
        EXPECT_GE(observed->allocation_calls, 1U);
        EXPECT_EQ(observed->block_count, 1U);
    }
    else
    {
        ADD_FAILURE() << "Completed task has no scratch usage";
    }
}

/// @brief Verify budget failure releases previous blocks and reports the original failure.
TEST(scratch_tests, budget_failure_releases_previous_blocks_and_reports_the_original_failure)
{
    counting_resource upstream;
    job_system_options options;
    options.worker_count = 1;
    options.scratch = {64, 64, &upstream};
    job_system system{options};
    auto root = system.dispatcher().try_run(
        "budget",
        [](job_context& context) noexcept
        {
            auto* resource = context.try_scratch();
            if (!resource || !resource->try_allocate(64, 64))
            {
                return job_result::failure(job_failure{job_errc::callback_failed});
            }

            if (!resource->try_allocate(1))
            {
                return job_result::failure(job_failure{job_errc::storage_exhausted});
            }

            return job_result::success();
        });
    EXPECT_FALSE(root.wait_result().has_value());
    const auto root_result = root.outcome();
    ASSERT_NE(root_result.error_if(), nullptr);
    EXPECT_EQ(root_result.error_if()->code, job_errc::storage_exhausted);
    EXPECT_EQ(upstream.live.load(), 0U);
    if (const auto observed = root.scratch_usage())
    {
        EXPECT_EQ(observed->allocation_calls, 1U);
        EXPECT_EQ(observed->requested_bytes, 64U);
        EXPECT_EQ(observed->reserved_bytes, 64U);
    }
    else
    {
        ADD_FAILURE() << "Completed task has no scratch usage";
    }
}

/// @brief Verify allocations are aligned and small allocations reuse a block.
TEST(scratch_tests, allocations_are_aligned_and_small_allocations_reuse_a_block)
{
    job_system system{1};
    auto root =
        system.dispatcher().run("aligned",
                                [](job_context& context)
                                {
                                    auto* resource = context.try_scratch();
                                    ASSERT_NE(resource, nullptr);
                                    EXPECT_EQ(resource->try_allocate(1, 0), nullptr);
                                    EXPECT_EQ(resource->try_allocate(1, 3), nullptr);
                                    auto* first = resource->try_allocate(1, 64);
                                    auto* second = resource->try_allocate(8, 64);
                                    ASSERT_NE(first, nullptr);
                                    ASSERT_NE(second, nullptr);
                                    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(first) % 64, 0U);
                                    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(second) % 64, 0U);
                                    EXPECT_NE(first, second);
                                });
    EXPECT_TRUE(root.wait_result().has_value());
    if (const auto observed = root.scratch_usage())
    {
        EXPECT_EQ(observed->allocation_calls, 2U);
        EXPECT_EQ(observed->block_count, 1U);
    }
    else
    {
        ADD_FAILURE() << "Completed task has no scratch usage";
    }
}
} // namespace atlas::jobs::tests
