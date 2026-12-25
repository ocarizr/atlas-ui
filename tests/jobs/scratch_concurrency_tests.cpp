/**
 * @file
 * @brief Behavioral coverage for scratch concurrency with isolated scenario ownership and cleanup.
 */

#include "job_system_fixture.hpp"

#include <atomic>
#include <barrier>

namespace atlas::jobs::tests
{
/// @brief Verify descendants can allocate concurrently from a borrowed parent resource.
TEST(scratch_tests, descendants_can_allocate_concurrently_from_a_borrowed_parent_resource)
{
    job_system system{2};

    /// @brief Scenario state for input, isolated per test and released through RAII.
    struct input
    {
        /// @brief Scenario-owned start used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        std::shared_ptr<std::barrier<>> start;
        /// @brief Scenario-owned count used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        std::shared_ptr<std::atomic<int>> count;
    };

    auto count = std::make_shared<std::atomic<int>>(0);
    auto start = std::make_shared<std::barrier<>>(2);
    auto root = system.dispatcher().run(
        "parent", input{start, count},
        [](job_context& context, input& data)
        {
            /// @brief Scenario state for child input, isolated per test and released through RAII.
            struct child_input
            {
                /// @brief Scenario-owned resource used to observe behavior and cleanup without
                /// sharing mutable state between tests.
                scratch_allocator* resource;
                /// @brief Scenario-owned shared used to observe behavior and cleanup without
                /// sharing mutable state between tests.
                input shared;
            };
            for (int index = 0; index < 2; ++index)
            {
                context.spawn("child", child_input{context.try_scratch(), data},
                              [](job_context&, child_input& child)
                              {
                                  child.shared.start->arrive_and_wait();
                                  ASSERT_NE(child.resource, nullptr);
                                  for (int allocation = 0; allocation < 32; ++allocation)
                                  {
                                      auto* value =
                                          static_cast<int*>(child.resource->try_allocate(64, 64));
                                      ASSERT_NE(value, nullptr);
                                      std::construct_at(value, 1);
                                      child.shared.count->fetch_add(*value);
                                  }
                              });
            }
        });
    EXPECT_TRUE(root.wait_result().has_value());
    EXPECT_EQ(count->load(), 64);
    if (const auto observed = root.scratch_usage())
    {
        EXPECT_EQ(observed->allocation_calls, 64U);
        EXPECT_EQ(observed->block_count, 1U);
    }
    else
    {
        ADD_FAILURE() << "Completed task has no scratch usage";
    }
}

/// @brief Verify invalid scratch configuration is rejected before starting workers.
TEST(scratch_tests, invalid_scratch_configuration_is_rejected_before_starting_workers)
{
    const auto rejects = [](const job_system_options& config)
    {
        job_system disabled{config};
        const auto status = disabled.initialization();
        ASSERT_NE(status.error_if(), nullptr);
        EXPECT_EQ(status.error_if()->code, job_errc::invalid_scratch);
        EXPECT_EQ(disabled.statistics().workers, 0U);
    };
    job_system_options options;
    options.scratch.block_size = 0;
    rejects(options);
    options.scratch.block_size = 64;
    options.scratch.max_reserved_bytes = 0;
    rejects(options);
    options.scratch.max_reserved_bytes = 64;
    options.scratch.upstream = nullptr;
    rejects(options);
}
} // namespace atlas::jobs::tests
