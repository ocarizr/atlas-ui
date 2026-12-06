/** @file @brief Independent coordinators receive only their own task completion signals. */
#include "../../libs/jobs/src/execution_context.hpp"
#include "../../libs/jobs/src/scheduler_state.hpp"
#include "job_system_fixture.hpp"

namespace atlas::jobs::tests
{
/// @brief Gates and waiters retire before the pool and all borrowed callback state.
class targeted_wait_tests : public testing::Test
{
  protected:
    static job_system_options options()
    {
        job_system_options result;
        result.worker_count = 2;
        result.profile_scheduler = true;
        return result;
    } ///< Two blocked workers keep idle false when the first source completes.

    void TearDown() override
    {
        first.open();
        second.open();
        waiters.clear();
        pool.shutdown();
    } ///< Release every controlled body before waiting threads and workers join.

    signal_gate first, second;         ///< Fixture lifetime covers all accepted borrowed payloads.
    job_system pool{options()};        ///< Own synchronization until all coordinator waits return.
    std::vector<std::jthread> waiters; ///< Joined explicitly even after failed assertions.
};

/// @brief Completion does not broadcast into another pending task's wait domain.
TEST_F(targeted_wait_tests, independent_task_completion_uses_a_targeted_signal)
{
    /// @brief Share the entry signal so an early test exit cannot destroy it under a callback.
    struct input
    {
        signal_gate* release; ///< Fixture-owned gate opens before teardown joins workers.
        std::shared_ptr<std::promise<detail::scheduler*>> entered; ///< Retained entry observation.
    };

    std::array<task_handle, 2> sources;
    std::array<std::future<detail::scheduler*>, 2> started;
    const std::array gates{&first, &second};
    for (std::size_t index = 0; index < sources.size(); ++index)
    {
        auto entered = std::make_shared<std::promise<detail::scheduler*>>();
        started[index] = entered->get_future();
        sources[index] =
            pool.dispatcher().run("held", input{gates[index], entered},
                                  [](job_context&, input& data)
                                  {
                                      data.entered->set_value(detail::current_scheduler);
                                      data.release->wait();
                                  });
    }

    for (auto& signal : started)
    {
        ASSERT_EQ(signal.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    }

    auto* runtime = started.front().get();
    EXPECT_EQ(started.back().get(), runtime);
    std::array<std::future<void>, 2> completed;
    for (std::size_t index = 0; index < sources.size(); ++index)
    {
        auto done = std::make_shared<std::promise<void>>();
        completed[index] = done->get_future();
        waiters.emplace_back(
            [task = sources[index], done]
            {
                try
                {
                    task.wait();
                    done->set_value();
                }
                catch (...)
                {
                    done->set_exception(std::current_exception());
                }
            });
    }

    bool registered = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{3};
    while (!registered && std::chrono::steady_clock::now() < deadline)
    {
        {
            const std::lock_guard lock{runtime->mutex};
            registered = runtime->progress_waiters == 2;
        }
        std::this_thread::yield();
    }

    ASSERT_TRUE(registered);
    const auto before = pool.profile_report();
    first.open();
    ASSERT_EQ(completed.front().wait_for(std::chrono::seconds{3}), std::future_status::ready);
    EXPECT_NO_THROW(completed.front().get());
    const auto after = pool.profile_report();
    EXPECT_EQ(after.coordinator_notify_all, before.coordinator_notify_all);
    EXPECT_EQ(after.coordinator_notify_one, before.coordinator_notify_one + 1);
    EXPECT_FALSE(sources.back().ready());
    second.open();
    ASSERT_EQ(completed.back().wait_for(std::chrono::seconds{3}), std::future_status::ready);
    EXPECT_NO_THROW(completed.back().get());
}

/// @brief Pumped callbacks may reset the wrapper while its pending wait retains the task result.
TEST_F(targeted_wait_tests, pumped_callback_can_reset_the_waiting_handle)
{
    auto target =
        std::make_shared<task_handle>(pool.dispatcher().run("held", &first,
                                                            [](job_context&, signal_gate*& gate)
                                                            {
                                                                gate->wait();
                                                            }));
    auto source = pool.dispatcher().run("ready",
                                        [](job_context&)
                                        {
                                        });
    source.wait();

    /// @brief Retain the reset target and borrow a fixture gate until callback retirement.
    struct input
    {
        std::shared_ptr<task_handle> target; ///< Wrapper being reset by its own coordinator.
        signal_gate* release;                ///< Fixture lifetime covers callback execution.
    };

    auto delivered =
        pool.dispatcher().callbacks().on_complete(source, "reset", input{target, &first},
                                                  [](job_context&, const task_handle&, input& data)
                                                  {
                                                      *data.target = {};
                                                      data.release->open();
                                                  });
    EXPECT_NO_THROW(target->wait());
    EXPECT_THROW(static_cast<void>(target->status()), std::invalid_argument);
    EXPECT_NO_THROW(delivered.wait());
}
} // namespace atlas::jobs::tests
