/**
 * @file
 * @brief Behavioral coverage for lifecycle with isolated scenario ownership and cleanup.
 */

#include <atlas/streaming/asset_streamer.hpp>
#include <future>
#include <gtest/gtest.h>
#include <latch>

#include <atomic>
#include <mutex>

namespace atlas::streaming::tests
{
/// @brief Verify rejects invalid limits.
TEST(streamer_lifecycle_tests, rejects_invalid_limits)
{
    jobs::job_system jobs{1};
    EXPECT_FALSE((asset_streamer{jobs, {}, {0, 1}}).valid());
    EXPECT_FALSE((asset_streamer{jobs, {}, {1, 0}}).valid());
    EXPECT_FALSE((asset_streamer{jobs, {}, {1, 1, 0}}).valid());
    EXPECT_FALSE((asset_streamer{jobs, {}, {1, 1, 4, 0, 0}}).valid());
    EXPECT_FALSE((asset_streamer{jobs, {}, {1, 1, 4, 0, 63}}).valid());
}

/// @brief Verify rejects invalid requests without callbacks.
TEST(streamer_lifecycle_tests, rejects_invalid_requests_without_callbacks)
{
    jobs::job_system jobs{1};
    asset_streamer streamer{jobs, {}, {4, 2}};
    std::atomic<bool> called{false};
    const auto callback = [&](const read_result&)
    {
        called = true;
    };
    const auto empty = streamer.try_read({"missing", 0, 1}, {});
    ASSERT_NE(empty.error_if(), nullptr);
    EXPECT_EQ(*empty.error_if(), admission_errc::missing_completion);
    const auto oversized = streamer.try_read({"missing", 0, 5}, callback);
    ASSERT_NE(oversized.error_if(), nullptr);
    EXPECT_EQ(*oversized.error_if(), admission_errc::read_limit);
    streamer.shutdown();
    const auto closed = streamer.try_read({"missing", 0, 1}, callback);
    ASSERT_NE(closed.error_if(), nullptr);
    EXPECT_EQ(*closed.error_if(), admission_errc::closed);
    streamer.shutdown();
    EXPECT_FALSE(called.load());
    EXPECT_EQ(streamer.statistics().completed, 0U);
    EXPECT_EQ(streamer.statistics().resident_bytes, 0U);
}

/// @brief Verify reports unknown and unbacked memory assets.
TEST(streamer_lifecycle_tests, reports_unknown_and_unbacked_memory_assets)
{
    jobs::job_system jobs{1};
    asset_streamer streamer{jobs, {{"unbacked", memory_asset{nullptr}}}};
    streamer
        .read({"unknown", 0, 0},
              [](const read_result& result)
              {
                  ASSERT_TRUE(std::holds_alternative<read_failure>(result));
                  EXPECT_EQ(std::get<read_failure>(result).code, read_errc::not_found);
              })
        .get();
    streamer
        .read({"unbacked", 0, 0},
              [](const read_result& result)
              {
                  ASSERT_TRUE(std::holds_alternative<read_failure>(result));
                  EXPECT_EQ(std::get<read_failure>(result).code, read_errc::invalid_data);
              })
        .get();
}

/// @brief Verify propagates callback failures and drains outstanding work.
TEST(streamer_lifecycle_tests, propagates_callback_failures_and_drains_outstanding_work)
{
    jobs::job_system jobs{1};
    asset_streamer streamer{jobs, {}};
    auto completion = streamer.read({"unknown", 0, 0},
                                    [](const read_result&) noexcept
                                    {
                                        return jobs::job_result::failure(
                                            jobs::job_failure{jobs::job_errc::callback_failed, 73});
                                    });
    const auto outcome = completion.get();
    EXPECT_EQ(outcome.delivery, delivery_status::callback_failed);
    if (!outcome.delivery_error)
    {
        FAIL() << "Rejected delivery must carry a job failure";
    }

    EXPECT_EQ(outcome.delivery_error->code, jobs::job_errc::callback_failed);
    EXPECT_EQ(outcome.delivery_error->detail, 73U);
    EXPECT_TRUE(streamer.shutdown());
}

/// @brief Verify rejects shutdown inside a completion job.
TEST(streamer_lifecycle_tests, rejects_shutdown_inside_a_completion_job)
{
    jobs::job_system jobs{1};
    asset_streamer streamer{jobs, {}};
    auto completion = streamer.read({"unknown", 0, 0},
                                    [&](const read_result&)
                                    {
                                        EXPECT_FALSE(streamer.shutdown());
                                    });
    EXPECT_TRUE(completion.get().delivered());
    EXPECT_TRUE(streamer.shutdown());
}

/// @brief Verify reports scheduler shutdown without calling the consumer on the wrong thread.
TEST(streamer_lifecycle_tests,
     reports_scheduler_shutdown_without_calling_the_consumer_on_the_wrong_thread)
{
    jobs::job_system jobs{1};
    asset_streamer streamer{jobs, {}};
    jobs.shutdown();
    bool called = false;
    auto completion = streamer.read({"unknown", 0, 0},
                                    [&](const read_result&)
                                    {
                                        called = true;
                                    });
    const auto outcome = completion.get();
    EXPECT_EQ(outcome.delivery, delivery_status::dispatch_rejected);
    if (!outcome.delivery_error)
    {
        FAIL() << "Rejected delivery must carry a job failure";
    }

    EXPECT_EQ(outcome.delivery_error->code, jobs::job_errc::stopped);
    EXPECT_FALSE(called);
}

/// @brief Verify rejects excess requests without calling their consumers.
TEST(streamer_lifecycle_tests, rejects_excess_requests_without_calling_their_consumers)
{
    // Open the gate before streamer destruction even if an assertion aborts.
    jobs::job_system jobs{2};
    asset_streamer streamer{jobs, {}, {4, 1}};

    /// @brief Scenario state for release gate, isolated per test and released through RAII.
    struct release_gate
    {
        std::shared_ptr<std::latch> ready =
            std::make_shared<std::latch>(1); ///< Lifetime extends through the joined completion.

        /// @brief One coordinator opens the gate, including on early return.
        void open()
        {
            if (!ready->try_wait())
            {
                ready->count_down();
            }
        }

        ~release_gate()
        {
            open();
        } ///< Unblock the worker on failed assertions.
    } release;

    auto accepted = streamer.read({"unknown", 0, 0},
                                  [ready = release.ready](const read_result&)
                                  {
                                      ready->wait();
                                  });
    std::atomic<bool> rejected_callback{false};
    const auto denied = streamer.try_read({"unknown", 0, 0},
                                          [&](const read_result&)
                                          {
                                              rejected_callback = true;
                                          });
    ASSERT_NE(denied.error_if(), nullptr);
    EXPECT_EQ(*denied.error_if(), admission_errc::request_limit);
    EXPECT_EQ(streamer.statistics().pending, 1U);
    release.open();
    accepted.get();
    streamer.shutdown();
    EXPECT_FALSE(rejected_callback.load());
}
} // namespace atlas::streaming::tests
