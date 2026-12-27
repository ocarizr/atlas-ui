/**
 * @file
 * @brief Behavioral coverage for file read with isolated scenario ownership and cleanup.
 */

#include <atlas/streaming/asset_streamer.hpp>
#include <gtest/gtest.h>

#include "temporary_assets.hpp"

#include <atomic>

namespace atlas::streaming::tests
{
/// @brief Scenario state for file read tests, isolated per test and released through RAII.
class file_read_tests : public testing::Test
{
  protected:
    /// @brief Scenario-owned assets used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    temporary_assets assets;
    /// @brief Scenario-owned jobs used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    jobs::job_system jobs{2};
};

/// @brief Verify loads only the requested range from a loose asset.
TEST_F(file_read_tests, loads_only_the_requested_range_from_a_loose_asset)
{
    assets.write();
    asset_streamer streamer{jobs, {{"menu", loose_file_asset{assets.path()}}}};
    streamer
        .read({"menu", 1, 2},
              [](const read_result& result)
              {
                  ASSERT_TRUE(std::holds_alternative<std::shared_ptr<const asset_bytes>>(result));
                  EXPECT_EQ(*std::get<std::shared_ptr<const asset_bytes>>(result),
                            (asset_bytes{'B', 'C'}));
              })
        .get();
    streamer.shutdown();
    EXPECT_TRUE(std::filesystem::remove(assets.path()));
}

/// @brief Cancellation releases reservations even when the registered generation has changed.
TEST_F(file_read_tests, cancellation_precedes_source_validation)
{
    assets.write();
    {
        asset_streamer streamer{jobs, {{"source", file_snapshot{assets.path()}}}};
        std::filesystem::resize_file(assets.path(), 2);
        std::stop_source stop;
        stop.request_stop();
        streamer
            .read({"source", 0, 4},
                  [](const read_result& result)
                  {
                      ASSERT_TRUE(std::holds_alternative<read_failure>(result));
                      EXPECT_EQ(std::get<read_failure>(result).code, read_errc::cancelled);
                  },
                  {.cancellation = stop.get_token()})
            .get();
        EXPECT_EQ(streamer.statistics().resident_bytes, 0U);
    }
    std::error_code resize_error;
    std::filesystem::resize_file(assets.path(), 1, resize_error);
    EXPECT_FALSE(resize_error);
}

/// @brief A failed source check remains observable even if no worker can deliver it.
TEST_F(file_read_tests, dispatch_rejection_preserves_source_invalidation)
{
    assets.write();
    asset_streamer streamer{jobs, {{"source", file_snapshot{assets.path()}}}};
    std::filesystem::resize_file(assets.path(), 1);
    jobs.shutdown();
    std::atomic_int calls{};
    auto ticket = streamer.read({"source", 0, 1},
                                [&](const read_result&)
                                {
                                    ++calls;
                                });
    const auto outcome = ticket.wait();
    EXPECT_EQ(outcome.failure, read_errc::source_changed);
    EXPECT_EQ(outcome.delivery, delivery_status::dispatch_rejected);
    EXPECT_EQ(calls.load(), 0);
    const auto stats = streamer.statistics();
    EXPECT_EQ(stats.completed, 1U);
    EXPECT_EQ(stats.failed, 1U);
    EXPECT_EQ(stats.pending, 0U);
    EXPECT_EQ(stats.resident_bytes, 0U);
}

/// @brief Verify reports missing files and keeps serving requests.
TEST_F(file_read_tests, reports_missing_files_and_keeps_serving_requests)
{
    asset_streamer streamer{jobs, {{"menu", loose_file_asset{assets.path()}}}};
    streamer
        .read({"menu", 0, 1},
              [](const read_result& result)
              {
                  ASSERT_TRUE(std::holds_alternative<read_failure>(result));
                  EXPECT_EQ(std::get<read_failure>(result).code, read_errc::io_error);
              })
        .get();
    assets.write();
    streamer
        .read({"menu", 0, 1},
              [](const read_result& result)
              {
                  ASSERT_TRUE(std::holds_alternative<std::shared_ptr<const asset_bytes>>(result));
                  EXPECT_EQ(*std::get<std::shared_ptr<const asset_bytes>>(result),
                            (asset_bytes{'A'}));
              })
        .get();
}

/// @brief Verify rejects ranges beyond the file without returning partial data.
TEST_F(file_read_tests, rejects_ranges_beyond_the_file_without_returning_partial_data)
{
    assets.write();
    asset_streamer streamer{jobs, {{"menu", loose_file_asset{assets.path()}}}};
    streamer
        .read({"menu", 3, 2},
              [](const read_result& result)
              {
                  ASSERT_TRUE(std::holds_alternative<read_failure>(result));
                  EXPECT_EQ(std::get<read_failure>(result).code, read_errc::out_of_range);
              })
        .get();
}

/// @brief Verify drains accepted file reads during shutdown.
TEST_F(file_read_tests, drains_accepted_file_reads_during_shutdown)
{
    assets.write();
    std::atomic<int> completed{0};
    asset_streamer streamer{jobs, {{"menu", loose_file_asset{assets.path()}}}};
    for (int index = 0; index < 16; ++index)
    {
        streamer.read({"menu", 0, 4},
                      [&](const read_result& result)
                      {
                          EXPECT_TRUE(
                              std::holds_alternative<std::shared_ptr<const asset_bytes>>(result));
                          ++completed;
                      });
    }

    streamer.shutdown();
    EXPECT_EQ(completed.load(), 16);
}
} // namespace atlas::streaming::tests
