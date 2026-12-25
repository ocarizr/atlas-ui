/** @file @brief Bounded I/O occupancy, queued cancellation and CPU-worker independence. */
#include "controlled_file_io.hpp"
#include <future>

namespace atlas::streaming::tests
{
/// @brief The third read stays queued while two pending I/O operations leave the CPU worker free.
TEST_F(file_pump_test, capacity_limits_real_submissions_and_leaves_cpu_worker_available)
{
    auto first = enqueue();
    auto second = enqueue();
    auto third = enqueue();
    ASSERT_TRUE(files->await_starts(2));
    EXPECT_FALSE(second.ready());
    EXPECT_FALSE(third.ready());
    {
        const std::lock_guard lock{files->mutex};
        EXPECT_EQ(files->starts, 2);
        EXPECT_EQ(files->pending.size(), 2);
    }
    auto cpu_ready = std::make_shared<std::promise<void>>();
    auto cpu_future = cpu_ready->get_future();
    jobs.dispatcher().run(jobs::job_label{"cpu.ready"}, cpu_ready,
                          [](jobs::job_context&, auto& promise)
                          {
                              promise->set_value();
                          });
    EXPECT_EQ(cpu_future.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    files->release();
    ASSERT_TRUE(files->await_starts(3));
    EXPECT_TRUE(first.wait_for(std::chrono::seconds{3}));
    EXPECT_TRUE(first.get().delivered());
}

/// @brief A queued stopped request retires without waiting for or opening an occupied native slot.
TEST_F(file_pump_test, queued_cancellation_retires_promptly_without_storage_admission)
{
    auto first = enqueue();
    auto second = enqueue();
    ASSERT_TRUE(files->await_starts(2));
    std::stop_source stop;
    auto cancelled = enqueue(stop.get_token());
    stop.request_stop();
    ASSERT_TRUE(cancelled.wait_for(std::chrono::seconds{3}));
    EXPECT_TRUE(cancelled.get().delivered());
    {
        const std::lock_guard lock{files->mutex};
        EXPECT_EQ(files->starts, 2);
        EXPECT_EQ(files->pending.size(), 2);
    }
    EXPECT_EQ(state->io_in_flight.load(), 2);
    EXPECT_FALSE(first.ready());
    EXPECT_FALSE(second.ready());
}

/// @brief Cancellation can invalidate acquired bytes before the ready delivery job runs.
TEST_F(file_pump_test, stop_after_acquisition_discards_the_complete_buffer)
{
    files->cancel_after_read.emplace();
    auto ticket = enqueue(files->cancel_after_read->get_token());
    ASSERT_TRUE(files->await_starts(1));
    files->release();
    ASSERT_TRUE(ticket.wait_for(std::chrono::seconds{3}));
    const auto outcome = ticket.wait();
    EXPECT_TRUE(outcome.delivered());
    EXPECT_EQ(outcome.failure, read_errc::cancelled);
    EXPECT_EQ(state->memory->resident.load(), 0U);
    EXPECT_EQ(state->failed, 1U);
    EXPECT_EQ(state->completed, 1U);
}
} // namespace atlas::streaming::tests
