/** @file @brief Concurrent allocation and cross-thread release contracts for shared resources. */
#include <algorithm>
#include <array>
#include <atlas/memory/checked_resource.hpp>
#include <chrono>
#include <condition_variable>
#include <gtest/gtest.h>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace atlas::memory::tests
{
/// @brief Each caller can allocate concurrently without requiring user-managed thread heaps.
TEST(memory_concurrency_tests, shares_resource_across_concurrent_owners)
{
    checked_resource resource{{true}};
    std::mutex mutex;
    std::condition_variable_any start;
    constexpr std::size_t worker_count = 4;
    std::size_t started = 0;
    std::array<bool, worker_count> ready{};
    const auto work = [&](std::stop_token stop, std::size_t worker)
    {
        {
            std::unique_lock lock{mutex};
            ++started;
            start.notify_all();
            ready[worker] = start.wait_for(lock, std::move(stop), std::chrono::seconds{5},
                                           [&]
                                           {
                                               return started == worker_count;
                                           });
            if (!ready[worker])
            {
                return;
            }
        }
        for (std::size_t index = 0; index < 1000; ++index)
        {
            const auto size = 64 + (index + worker) % 512;
            auto attempt = resource.try_allocate(size, 64);
            if (!attempt.has_value())
            {
                return;
            }

            std::ranges::fill(attempt.value_if()->bytes(), std::byte{0x25});
        }
    };

    std::array<std::jthread, worker_count> workers;
    for (std::size_t worker = 0; worker < workers.size(); ++worker)
    {
        workers[worker] = std::jthread{work, worker};
    }

    for (std::size_t worker = 0; worker < workers.size(); ++worker)
    {
        workers[worker].join();
        EXPECT_TRUE(ready[worker]) << "Worker " << worker << " timed out at the start gate";
    }

    const auto report = resource.statistics();
    EXPECT_EQ(report.allocation_calls, 4000);
    EXPECT_EQ(report.deallocation_calls, 4000);
    EXPECT_EQ(report.live_requested_bytes, 0);
}

/// @brief Joining publishes ownership to the coordinator, which releases through the same resource.
TEST(memory_concurrency_tests, releases_worker_allocation_on_coordinator)
{
    checked_resource resource{{true}};
    std::optional<allocation> storage;
    std::jthread worker{[&]
                        {
                            auto attempt = resource.try_allocate(4096, 256);
                            if (auto* owned = attempt.value_if())
                            {
                                storage.emplace(std::move(*owned));
                            }
                        }};
    worker.join();
    ASSERT_TRUE(storage.has_value());
    EXPECT_EQ(resource.statistics().live_requested_bytes, 4096);
    storage.reset();
    EXPECT_EQ(resource.statistics().live_requested_bytes, 0);
    EXPECT_EQ(resource.statistics().deallocation_calls, 1U);
}
} // namespace atlas::memory::tests
