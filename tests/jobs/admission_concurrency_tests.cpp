/**
 * @file
 * @brief Concurrent producer saturation and repeatable recovery.
 */

#include "job_system_fixture.hpp"

#include <array>
#include <barrier>
#include <thread>

namespace atlas::jobs::tests
{
/// @brief Closing roots preserves child admission policy and joins accepted work at capacity.
TEST(admission_concurrency_tests, shutdown_drains_partial_fan_out_after_closing_roots)
{
    job_system_options options;
    options.max_admission_records = 4;
    signal_gate release;
    std::promise<void> started;
    auto ready = started.get_future();
    std::atomic<int> calls{0};
    job_system system{options};

    /// @brief Controlled root body kept open while the coordinator closes admission.
    struct input
    {
        signal_gate* release;        ///< Opened after root admission is observed closed.
        std::promise<void>* started; ///< Publish the accepted child's registration.
        std::atomic<int>* calls;     ///< Count accepted child execution after shutdown starts.
    };

    auto root = system.dispatcher().run("root", input{&release, &started, &calls},
                                        [](job_context& context, input& data) noexcept
                                        {
                                            context.spawn("accepted", data.calls,
                                                          [](job_context&, auto& count)
                                                          {
                                                              ++*count;
                                                          });
                                            data.started->set_value();
                                            data.release->wait();
                                            return context
                                                .try_spawn("rejected",
                                                           [](job_context&)
                                                           {
                                                               FAIL();
                                                           })
                                                .admission();
                                        });
    EXPECT_EQ(ready.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    std::atomic<bool> closed{false};
    std::jthread opener(
        [&]
        {
            job_graph empty;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{3};
            while (std::chrono::steady_clock::now() < deadline)
            {
                // Empty results retire immediately without needing the blocked worker.
                const auto attempt = system.submit_graph(empty).admission();
                if (const auto* failure = attempt.error_if();
                    failure && failure->code == job_errc::stopped)
                {
                    closed = true;
                    break;
                }

                std::this_thread::yield();
            }

            release.open();
        });
    system.shutdown();
    opener.join();
    EXPECT_TRUE(closed.load());
    EXPECT_FALSE(root.wait_result().has_value());
    const auto root_result = root.outcome();
    ASSERT_NE(root_result.error_if(), nullptr);
    EXPECT_EQ(root_result.error_if()->code, job_errc::capacity_exceeded);
    EXPECT_EQ(system.statistics().admission_rejected, 1U);
    EXPECT_EQ(calls.load(), 1);
    EXPECT_EQ(system.statistics().completed, 2U);
    root = {};
    EXPECT_EQ(system.statistics().admission_records, 0U);
}

/// @brief Competing producers cannot over-admit or lose accepted work across recovery rounds.
TEST(admission_concurrency_tests, producers_share_an_atomic_limit_and_recover)
{
    job_system_options options;
    options.worker_count = 2;
    options.max_admission_records = 8;
    job_system system{options};
    std::atomic<int> calls{0};
    for (int round = 0; round < 8; ++round)
    {
        std::array<task_handle, 32> retained;
        std::atomic<int> rejected{0};
        std::barrier start{4};
        {
            std::array<std::jthread, 4> producers;
            for (std::size_t producer = 0; producer < producers.size(); ++producer)
            {
                producers[producer] = std::jthread(
                    [&, producer]
                    {
                        start.arrive_and_wait();
                        for (std::size_t index = 0; index < 8; ++index)
                        {
                            auto& slot = retained[producer * 8 + index];
                            slot = system.dispatcher().try_run("producer", &calls,
                                                               [](job_context&, auto& count)
                                                               {
                                                                   ++*count;
                                                               });
                            const auto admission = slot.admission();
                            if (const auto* error = admission.error_if();
                                error && error->code == job_errc::capacity_exceeded)
                            {
                                ++rejected;
                            }
                        }
                    });
            }
        }
        system.wait_idle();
        EXPECT_EQ(rejected.load(), 24);
        EXPECT_EQ(calls.load(), (round + 1) * 8);
        EXPECT_EQ(system.statistics().admission_records, 8U);
        retained = {};
        EXPECT_EQ(system.statistics().admission_records, 0U);
    }

    system.shutdown();
    EXPECT_EQ(system.statistics().admission_peak, 8U);
    EXPECT_EQ(system.statistics().admission_rejected, 192U);
    EXPECT_EQ(system.statistics().submitted, system.statistics().completed);
}

/// @brief Shutdown joins saturated work and leaves retained failure outcomes observable.
TEST(admission_concurrency_tests, shutdown_drains_failures_at_capacity)
{
    job_system_options options;
    options.max_admission_records = 3;
    job_system system{options};
    std::array<task_handle, 3> retained;
    for (auto& task : retained)
    {
        task = system.dispatcher().run("failure",
                                       [](job_context&) noexcept
                                       {
                                           return job_result::failure(
                                               job_failure{job_errc::callback_failed, 42});
                                       });
    }

    system.shutdown();
    EXPECT_EQ(system.statistics().completed, 3U);
    EXPECT_EQ(system.statistics().failed, 3U);
    EXPECT_EQ(system.statistics().admission_records, 3U);
    for (const auto& task : retained)
    {
        const auto task_result = task.outcome();
        ASSERT_NE(task_result.error_if(), nullptr);
        EXPECT_EQ(task_result.error_if()->code, job_errc::callback_failed);
        EXPECT_EQ(task_result.error_if()->detail, 42U);
    }

    retained = {};
    EXPECT_EQ(system.statistics().admission_records, 0U);
}
} // namespace atlas::jobs::tests
