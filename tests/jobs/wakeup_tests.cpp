/** @file @brief Controlled readiness notifications and parallel successor liveness. */
#include "../../libs/jobs/src/execution_context.hpp"
#include "../../libs/jobs/src/scheduler_state.hpp"
#include <atlas/jobs/job_system.hpp>
#include <gtest/gtest.h>

#include <array>
#include <future>
#include <mutex>

namespace atlas::jobs::tests
{
namespace
{
/// @brief Release blocked bodies on early exit; tasks retain independent future copies.
class promise_gate
{
  public:
    /// @brief Always release work before the enclosing runtime begins shutdown.
    ~promise_gate()
    {
        try
        {
            open();
        }
        catch (...)
        {
            std::terminate();
        }
    }

    /// @brief Copy the signal without borrowing this test helper's lifetime.
    std::shared_future<void> future() const
    {
        return future_;
    }

    /// @brief Release all copies exactly once, including during stack unwinding.
    void open()
    {
        std::call_once(opened_,
                       [this]
                       {
                           promise_.set_value();
                       });
    }

  private:
    std::promise<void> promise_;                                     ///< Owned release signal.
    std::shared_future<void> future_{promise_.get_future().share()}; ///< Task-owned copies.
    std::once_flag opened_; ///< Explicit release and destructor may both open the gate.
};
} // namespace

/// @brief Both task waits and idle waits ignore intermediate descendant completions.
class joined_wakeup_tests : public testing::TestWithParam<bool>
{
};

/// @brief Unrelated leaf completion must not broadcast to a coordinator waiting on the join.
TEST_P(joined_wakeup_tests, child_completion_does_not_notify_an_unfinished_parent_or_idle_wait)
{
    job_system_options options;
    options.worker_count = 1;
    options.profile_scheduler = true;
    job_system pool{options};
    promise_gate release_root;
    promise_gate release_last;
    std::promise<detail::scheduler*> entered;
    auto runtime_ready = entered.get_future();
    std::promise<void> children_retired;
    auto last_started = children_retired.get_future();

    /// @brief Test-owned signals remain alive until the controlled worker and waiter join.
    struct input
    {
        std::promise<detail::scheduler*>* entered; ///< Publishes the protected waiter registry.
        std::promise<void>* retired;   ///< Last FIFO body starts after earlier leaves retire.
        std::shared_future<void> root; ///< Hold parent admission until the waiter registers.
        std::shared_future<void> last; ///< Prevent root completion and idle during observation.
    };

    const auto root = pool.dispatcher().run(
        "parent", input{&entered, &children_retired, release_root.future(), release_last.future()},
        [](job_context& context, input& data)
        {
            data.entered->set_value(detail::current_scheduler);
            data.root.wait();
            for (int index = 0; index < 7; ++index)
            {
                context.spawn("leaf",
                              [](job_context&)
                              {
                              });
            }

            context.spawn("last", &data,
                          [](job_context&, input*& parent)
                          {
                              parent->retired->set_value();
                              parent->last.wait();
                          });
        });
    const auto entered_status = runtime_ready.wait_for(std::chrono::seconds{3});
    if (entered_status != std::future_status::ready)
    {
        release_root.open();
        release_last.open();
        pool.shutdown();
    }

    ASSERT_EQ(entered_status, std::future_status::ready);
    auto* runtime = runtime_ready.get();
    std::jthread waiter{[&, idle = GetParam()]
                        {
                            if (idle)
                            {
                                pool.wait_idle();
                            }
                            else
                            {
                                root.wait();
                            }
                        }};
    bool registered = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{3};
    while (!registered && std::chrono::steady_clock::now() < deadline)
    {
        {
            const std::lock_guard lock{runtime->mutex};
            registered = runtime->progress_waiters != 0;
        }
        std::this_thread::yield();
    }

    const auto before = pool.profile_report().coordinator_notify_all;
    release_root.open();
    const auto last_status = last_started.wait_for(std::chrono::seconds{3});
    const auto after = pool.profile_report().coordinator_notify_all;
    release_last.open();
    waiter.join();
    root.wait();
    EXPECT_TRUE(registered);
    EXPECT_EQ(last_status, std::future_status::ready);
    EXPECT_EQ(after, before);
}

INSTANTIATE_TEST_SUITE_P(wait_kinds, joined_wakeup_tests, testing::Bool());

/// @brief Busy workers need no wakeup, and an unmet prerequisite creates no eligible work.
TEST(wakeup_tests, busy_worker_admission_does_not_notify_workers)
{
    job_system_options options;
    options.worker_count = 1;
    options.profile_scheduler = true;
    job_system pool{options};
    auto started = std::make_shared<std::promise<void>>();
    auto running = started->get_future();
    promise_gate release;
    auto gate = release.future();

    /// @brief Owned signals outlive the blocked task and its worker.
    struct input
    {
        std::shared_ptr<std::promise<void>> started; ///< Publishes entry into the controlled body.
        std::shared_future<void> gate;               ///< Test-controlled release before draining.
    };

    const auto source = pool.dispatcher().run("blocked", input{started, gate},
                                              [](job_context&, input& data)
                                              {
                                                  data.started->set_value();
                                                  data.gate.wait();
                                              });
    const auto ready = running.wait_for(std::chrono::seconds{5});
    if (ready != std::future_status::ready)
    {
        release.open();
    }

    ASSERT_EQ(ready, std::future_status::ready);
    const auto before = pool.profile_report();
    const auto dependent = pool.dispatcher().fence("dependent", {source});
    const auto queued = pool.dispatcher().fence("queued", {});
    const auto legacy = pool.submit(
        []
        {
        });
    const auto after = pool.profile_report();
    release.open();
    dependent.wait();
    queued.wait();
    pool.wait(legacy);
    pool.shutdown();
    EXPECT_EQ(after.notify_one, before.notify_one);
    EXPECT_EQ(after.notify_all, before.notify_all);
    EXPECT_EQ(pool.profile_report().notify_all, 0U);
}

/// @brief One completion must wake enough workers for a fan-out whose bodies overlap.
TEST(wakeup_tests, successor_publication_wakes_parallel_workers)
{
    job_system_options options;
    options.worker_count = 4;
    options.profile_scheduler = true;
    job_system pool{options};
    promise_gate release_source;
    const auto source = pool.dispatcher().run("source", release_source.future(),
                                              [](job_context&, std::shared_future<void>& gate)
                                              {
                                                  gate.wait();
                                              });
    promise_gate release_children;
    const auto child_gate = release_children.future();

    /// @brief A successor signals entry before holding its worker at the common gate.
    struct input
    {
        std::shared_ptr<std::promise<void>> started; ///< Independently observed body entry.
        std::shared_future<void> gate; ///< Released before assertions and runtime teardown.
    };

    std::array<std::future<void>, 4> started;
    std::array<task_handle, 4> children;
    for (std::size_t index = 0; index < children.size(); ++index)
    {
        auto signal = std::make_shared<std::promise<void>>();
        started[index] = signal->get_future();
        children[index] =
            pool.dispatcher().after(source, "child", input{std::move(signal), child_gate},
                                    [](job_context&, input& data)
                                    {
                                        data.started->set_value();
                                        data.gate.wait();
                                    });
    }

    release_source.open();
    std::array<std::future_status, 4> statuses;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
    for (std::size_t index = 0; index < started.size(); ++index)
    {
        statuses[index] = started[index].wait_until(deadline);
    }

    release_children.open();
    pool.shutdown();
    for (std::size_t index = 0; index < children.size(); ++index)
    {
        EXPECT_EQ(statuses[index], std::future_status::ready);
        EXPECT_EQ(children[index].status(), job_status::succeeded);
    }

    const auto report = pool.profile_report();
    EXPECT_EQ(report.notify_all, 0U);
    EXPECT_LE(report.notify_one, 5U);
}

} // namespace atlas::jobs::tests
