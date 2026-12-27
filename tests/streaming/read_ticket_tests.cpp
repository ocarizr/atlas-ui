/** @file @brief Independent acquisition and delivery outcomes across storage routes. */
#include "bundle_fixture.hpp"
#include <atlas/jobs/execution.hpp>
#include <atomic>
#include <future>
#include <latch>

namespace atlas::streaming::tests
{
static_assert(std::is_constructible_v<read_completion, jobs::job_result (*)(read_result) noexcept>);
static_assert(!std::is_constructible_v<read_completion, jobs::job_result (*)(read_result)>);
static_assert(!std::is_constructible_v<typed_read_completion, bool (*)(read_stamp, read_result)>);

/// @brief A source failure survives both a successful delivery and a callback failure.
TEST(read_tickets, reports_source_and_callback_independently)
{
    jobs::job_system jobs{1};
    asset_streamer streamer{jobs, {}};
    int deliveries{};
    auto ticket =
        streamer.read({"missing", 0, 1},
                      [&](const read_result& result)
                      {
                          ++deliveries;
                          EXPECT_EQ(std::get<read_failure>(result).code, read_errc::not_found);
                      });
    auto outcome = ticket.wait();
    ASSERT_TRUE(outcome.failure);
    EXPECT_EQ(outcome.failure, read_errc::not_found);
    EXPECT_TRUE(outcome.delivered());
    EXPECT_TRUE(ticket.ready());
    EXPECT_TRUE(ticket.poll().value_or(read_outcome{}).delivered());
    ticket.get();
    EXPECT_FALSE(ticket.valid());
    auto rejected =
        streamer.read({"missing", 0, 1},
                      [&](const read_result&) noexcept
                      {
                          ++deliveries;
                          return jobs::job_result::failure(jobs::job_errc::callback_failed, 17U);
                      });
    const auto failed = rejected.wait();
    EXPECT_EQ(failed.delivery, delivery_status::callback_failed);
    ASSERT_TRUE(failed.failure);
    EXPECT_EQ(failed.failure, read_errc::not_found);
    EXPECT_EQ(failed.delivery_error.value_or(jobs::job_failure{}).detail, 17U);
    EXPECT_EQ(deliveries, 2);
    EXPECT_EQ(streamer.statistics().completed, 2U);
    EXPECT_EQ(streamer.statistics().failed, 2U);
    EXPECT_EQ(streamer.statistics().pending, 0U);
    EXPECT_EQ(streamer.statistics().resident_bytes, 0U);
}

/// @brief A worker on the only CPU thread can register a continuation and leave.
TEST(read_tickets, rejects_waits_even_when_ready_and_allows_worker_continuations)
{
    jobs::job_system jobs{1};
    asset_streamer streamer{jobs, {}};
    auto signalled = std::make_shared<std::atomic_bool>(false);
    read_ticket ticket;
    const auto submit = jobs.submit(
        [&]
        {
            ticket = streamer.read({"missing", 0, 1},
                                   [](const read_result&)
                                   {
                                   });
            EXPECT_FALSE(ticket.poll());
            EXPECT_TRUE(ticket.then(
                [signalled](read_outcome outcome) noexcept
                {
                    signalled->store(outcome.delivered());
                }));
            EXPECT_EQ(ticket.wait().delivery, delivery_status::wrong_thread);
            EXPECT_FALSE(ticket.wait_for(std::chrono::milliseconds{1}));
        });
    const auto waiting = jobs.wait_result(submit);
    EXPECT_TRUE(waiting.has_value());
    streamer.shutdown();
    EXPECT_TRUE(signalled->load());
    const auto observe = jobs.submit(
        [&]
        {
            EXPECT_TRUE(ticket.ready());
            EXPECT_EQ(ticket.get().delivery, delivery_status::wrong_thread);
        });
    const auto getting = jobs.wait_result(observe);
    EXPECT_TRUE(getting.has_value());
    EXPECT_TRUE(ticket.valid());
    ticket.get();
}

/// @brief An already completed ticket still notifies exactly one late subscriber.
TEST(read_tickets, notifies_late_once_without_allowing_recursive_waits)
{
    jobs::job_system jobs{1};
    asset_streamer streamer{jobs, {}};
    auto ticket = streamer.read({"missing", 0, 1},
                                [](const read_result&)
                                {
                                });
    EXPECT_TRUE(ticket.wait().delivered());
    int calls{};
    const auto observe = [&](read_outcome outcome) noexcept
    {
        ++calls;
        EXPECT_FALSE(jobs::is_coordinator_thread());
        EXPECT_EQ(outcome.failure, read_errc::not_found);
        EXPECT_EQ(streamer.statistics().pending, 0U);
    };
    EXPECT_TRUE(ticket.then(observe));
    EXPECT_FALSE(ticket.then(observe));
    EXPECT_EQ(calls, 1);
    EXPECT_TRUE(jobs::is_coordinator_thread());
}

/// @brief Single-resource scenarios for ready, storage-backed and multi-chunk deliveries.
class mounted_read_tickets : public testing::TestWithParam<std::string>
{
  protected:
    /// @brief Build the same logical asset and budgets through each mount type.
    void SetUp() override
    {
        const auto directory = files.path().parent_path();
        const streamer_limits limits{
            .max_pending_requests = 1, .max_resident_bytes = 19, .max_bundle_temporary_bytes = 16};
        if (GetParam() == "bundle")
        {
            ASSERT_NO_FATAL_FAILURE(write_package(directory));
            storage = std::make_unique<catalog_streamer>(
                pool, bundle_mount{directory, "manifest.bin"}, limits);
            return;
        }

        const std::string_view logical = "Play\nSettings\nQuit\n";
        const auto catalog = assets::catalog::compile(
            {reference.id.space,
             2,
             {{reference, {"localization", "menu.bin"}, 7, logical.size()}}});
        storage_mount mount;
        if (GetParam() == "loose")
        {
            std::ofstream{files.path(), std::ios::binary} << logical;
            const std::array roots{source_root{"localization", directory}};
            auto prepared = prepare_loose_mount(catalog, roots);
            ASSERT_TRUE(prepared);
            mount = std::move(*prepared);
        }
        else
        {
            auto source = std::make_shared<const asset_bytes>(logical.begin(), logical.end());
            mount =
                storage_mount{{{"source", memory_asset{source}}}, {{reference, 7, "source", 0}}};
        }

        storage = std::make_unique<catalog_streamer>(pool, catalog, std::move(mount), limits);
    }

    /// @brief Release a gated consumer before joining even on a failed assertion.
    void TearDown() override
    {
        release_consumer();
        storage.reset();
        pool.shutdown();
    }

    /// @brief Only the coordinator opens the latch, at most once.
    void release_consumer()
    {
        if (!released)
        {
            release.count_down();
            released = true;
        }
    }

    /// @brief All terminal outcomes retire exactly one operation and release internal charges.
    void check_retirement(std::size_t failures, std::size_t held = 0)
    {
        const auto stats = storage->statistics();
        EXPECT_EQ(stats.pending, 0U);
        EXPECT_EQ(stats.completed, 1U);
        EXPECT_EQ(stats.failed, failures);
        EXPECT_EQ(stats.resident_bytes, held);
        EXPECT_EQ(stats.bundle_temporary_bytes, 0U);
        EXPECT_EQ(stats.io_in_flight, 0U);
    }

    temporary_assets files;   ///< Storage isolated from concurrent fixture instances.
    jobs::job_system pool{1}; ///< Single CPU worker.
    const assets::asset_ref reference{fixture_reference()}; ///< Common asset.
    std::unique_ptr<catalog_streamer> storage;              ///< Current mount.
    std::stop_source stop;                                  ///< Explicit cancellation.
    bool released{};                                        ///< Coordinator-only latch ownership.
    std::latch release{1};                                  ///< Controlled slow consumer.
    std::promise<void> entered;                ///< Signal successful delivery before blocking.
    std::shared_ptr<const asset_bytes> output; ///< Only the consumer may pin these bytes.
    std::atomic_int calls{};                   ///< Successful callback admissions.
};

/// @brief Stop before acquisition yields one delivered cancellation and no retained bytes.
TEST_P(mounted_read_tickets, pre_cancelled)
{
    stop.request_stop();
    auto ticket =
        storage->read_full({reference, 19, 7},
                           [this](read_stamp, const read_result& result)
                           {
                               ++calls;
                               ASSERT_TRUE(std::holds_alternative<read_failure>(result));
                               EXPECT_EQ(std::get<read_failure>(result).code, read_errc::cancelled);
                           },
                           {.cancellation = stop.get_token()});
    const auto outcome = ticket.wait();
    EXPECT_TRUE(outcome.delivered());
    EXPECT_EQ(outcome.failure, read_errc::cancelled);
    EXPECT_EQ(calls.load(), 1);
    check_retirement(1);
}

/// @brief Callback captures retire before signaling, while retained bytes survive source teardown.
TEST_P(mounted_read_tickets, cancellation_after_delivery_does_not_retract_bytes)
{
    auto token = std::make_shared<int>();
    const std::weak_ptr<int> weak{token};
    auto started = entered.get_future();
    auto ticket = storage->read_full({reference, 19, 7},
                                     [this, pin = std::move(token)](read_stamp, read_result result)
                                     {
                                         ++calls;
                                         output = std::get<std::shared_ptr<const asset_bytes>>(
                                             std::move(result));
                                         entered.set_value();
                                         release.wait();
                                     },
                                     {.cancellation = stop.get_token()});
    ASSERT_EQ(started.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    EXPECT_FALSE(weak.expired());
    EXPECT_FALSE(ticket.ready());
    EXPECT_EQ(storage->statistics().pending, 1U);
    EXPECT_EQ(storage->statistics().resident_bytes, 19U);
    EXPECT_EQ(storage->statistics().bundle_temporary_bytes, 0U);
    stop.request_stop();
    release_consumer();
    const auto outcome = ticket.wait();
    EXPECT_TRUE(outcome.delivered());
    EXPECT_FALSE(outcome.failure);
    EXPECT_TRUE(weak.expired());
    EXPECT_EQ(calls.load(), 1);
    check_retirement(0, 19);
    storage.reset();
    ASSERT_TRUE(output);
    EXPECT_EQ(std::string(output->begin(), output->end()), "Play\nSettings\nQuit\n");
    output.reset();
    EXPECT_TRUE(ticket.wait().delivered());
}

/// @brief Typed consumer errors survive the catalog stamp adapter without becoming read errors.
TEST_P(mounted_read_tickets, consumer_failure)
{
    auto ticket = storage->read_full({reference, 19, 7},
                                     [this](read_stamp, const read_result&) noexcept
                                     {
                                         ++calls;
                                         return jobs::job_result::failure(
                                             jobs::job_errc::callback_failed, 29U);
                                     });
    storage->shutdown();
    const auto outcome = ticket.wait();
    EXPECT_EQ(outcome.delivery, delivery_status::callback_failed);
    EXPECT_FALSE(outcome.failure);
    EXPECT_EQ(outcome.delivery_error.value_or(jobs::job_failure{}).detail, 29U);
    EXPECT_EQ(calls.load(), 1);
    check_retirement(1);
}

/// @brief No fallback delivery on the wrong thread if CPU dispatch is unavailable.
TEST_P(mounted_read_tickets, dispatch_failure)
{
    pool.shutdown();
    auto ticket = storage->read_full({reference, 19, 7},
                                     [this](read_stamp, const read_result&)
                                     {
                                         ++calls;
                                     });
    storage->shutdown();
    EXPECT_EQ(ticket.wait().delivery, delivery_status::dispatch_rejected);
    EXPECT_EQ(calls.load(), 0);
    check_retirement(1);
}

INSTANTIATE_TEST_SUITE_P(backing, mounted_read_tickets,
                         testing::Values("memory", "loose", "bundle"),
                         [](const testing::TestParamInfo<std::string>& scenario)
                         {
                             return scenario.param;
                         });
} // namespace atlas::streaming::tests
