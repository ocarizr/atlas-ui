/** @file @brief Application-owned memory policy shared by independent job and streaming libraries.
 */
#include "temporary_assets.hpp"
#include <atlas/jobs/job_system.hpp>
#include <atlas/memory/memory_resource.hpp>
#include <atlas/streaming/asset_streamer.hpp>
#include <cstdint>
#include <gtest/gtest.h>

namespace atlas::memory::tests
{
/// @brief PMR and checked callers share one accounting policy and preserve independent ownership.
TEST(memory_consumer_tests, pmr_and_checked_allocations_balance_the_same_resource)
{
    memory_resource resource{{true}};
    const memory_resource other{{true}};
    EXPECT_TRUE(resource.is_equal(resource));
    EXPECT_FALSE(resource.is_equal(other));

    {
        auto block = resource.try_allocate(32, 16);
        ASSERT_TRUE(block.has_value());
        auto* empty = resource.allocate(0, 64);
        EXPECT_EQ(reinterpret_cast<std::uintptr_t>(empty) % 64, 0U);
        EXPECT_EQ(resource.statistics().allocation_calls, 2U);
        EXPECT_EQ(resource.statistics().live_requested_bytes, 32U);
        resource.deallocate(empty, 0, 64);
        EXPECT_EQ(resource.statistics().deallocation_calls, 1U);
        EXPECT_EQ(resource.statistics().live_requested_bytes, 32U);
    }
    EXPECT_EQ(resource.statistics().deallocation_calls, 2U);
    EXPECT_EQ(resource.statistics().live_requested_bytes, 0U);
    EXPECT_EQ(other.statistics().allocation_calls, 0U);
}

/// @brief Job scratch uses the injected allocator and releases blocks after task completion.
TEST(memory_consumer_tests, job_scopes_return_upstream_blocks)
{
    const auto resource = make_resource({true});
    jobs::job_system_options options;
    options.worker_count = 3;
    options.scratch.upstream = resource.get();
    jobs::job_system pool{options};
    std::vector<jobs::task_handle> handles;
    handles.reserve(16);
    for (int index = 0; index < 16; ++index)
    {
        handles.push_back(pool.dispatcher().run("memory.scratch",
                                                [](jobs::job_context& context)
                                                {
                                                    std::pmr::vector<std::uint64_t> values{
                                                        &context.scratch()};
                                                    values.resize(1024, 25);
                                                    EXPECT_EQ(values.back(), 25);
                                                }));
    }

    for (const auto& handle : handles)
    {
        handle.wait();
    }

    pool.shutdown();
    EXPECT_GT(resource->statistics().allocation_calls, 0);
    EXPECT_EQ(resource->statistics().live_requested_bytes, 0);
    EXPECT_EQ(resource->statistics().allocation_calls, resource->statistics().deallocation_calls);
}

/// @brief A loose-file result pins the same application-selected allocator after service shutdown.
TEST(memory_consumer_tests, streamed_buffers_retain_allocator_after_services_are_destroyed)
{
    streaming::tests::temporary_assets assets;
    assets.write();
    auto resource = make_resource({true});
    const std::weak_ptr<memory_resource> weak = resource;
    std::shared_ptr<const streaming::asset_bytes> retained;
    {
        jobs::job_system_options options;
        options.worker_count = 2;
        options.scratch.upstream = resource.get();
        jobs::job_system pool{options};
        streaming::asset_streamer streamer{
            pool, {{"data", streaming::loose_file_asset{assets.path()}}}, {}, resource};
        streamer
            .read({"data", 0, 4},
                  [&retained](streaming::read_result result)
                  {
                      retained = std::get<std::shared_ptr<const streaming::asset_bytes>>(
                          std::move(result));
                  })
            .get();
        streamer.shutdown();
        pool.shutdown();
    }
    ASSERT_TRUE(retained);
    EXPECT_EQ(*retained, (streaming::asset_bytes{'A', 'B', 'C', 'D'}));
    EXPECT_GE(resource->statistics().live_requested_bytes, 4);
    resource.reset();
    EXPECT_FALSE(weak.expired());
    retained.reset();
    EXPECT_TRUE(weak.expired());
}

/// @brief Cancellation must release admission without requesting a payload allocation.
TEST(memory_consumer_tests, cancelled_reads_do_not_allocate_payloads)
{
    const auto resource = make_resource({true});
    jobs::job_system pool{1};
    streaming::asset_streamer streamer{
        pool, {{"data", streaming::loose_file_asset{"does-not-exist"}}}, {}, resource};
    std::stop_source stop;
    stop.request_stop();
    streamer
        .read({"data", 0, 4},
              [](streaming::read_result result)
              {
                  ASSERT_TRUE(std::holds_alternative<streaming::read_failure>(result));
                  EXPECT_EQ(std::get<streaming::read_failure>(result).code,
                            streaming::read_errc::cancelled);
              },
              {jobs::job_priority::background, stop.get_token()})
        .get();
    streamer.shutdown();
    EXPECT_EQ(resource->statistics().allocation_calls, 0);
    EXPECT_EQ(streamer.statistics().resident_bytes, 0);
}

/// @brief Exceptions in the consumer cannot strand its prepared output or shared allocator bytes.
TEST(memory_consumer_tests, callback_failure_releases_shared_resource_payload)
{
    const auto resource = make_resource({true});
    const auto input = std::make_shared<const streaming::asset_bytes>(256, std::uint8_t{25});
    jobs::job_system pool{2};
    streaming::asset_streamer streamer{
        pool, {{"data", streaming::memory_asset{input}}}, {}, resource};
    auto finished = streamer.read({"data", 0, input->size()},
                                  [](const streaming::read_result&)
                                  {
                                      throw std::runtime_error{"controlled callback failure"};
                                  });
    EXPECT_THROW(finished.get(), std::runtime_error);
    streamer.shutdown();
    EXPECT_GT(resource->statistics().allocation_calls, 0);
    EXPECT_EQ(resource->statistics().live_requested_bytes, 0);
}
} // namespace atlas::memory::tests
