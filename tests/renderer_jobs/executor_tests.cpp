/** @file @brief Joined task success, failure and scheduler lifetime contracts. */
#include <atlas/jobs/job_system.hpp>
#include <atlas/renderer_jobs/executor.hpp>
#include <future>
#include <gtest/gtest.h>
#include <thread>

namespace atlas::renderer_jobs::tests
{
/// @brief Controlled overlap proves two worker bodies are active without arbitrary sleeps.
struct overlap_gate
{
    std::atomic<unsigned> arrived{0}; ///< Publish simultaneous entry.
    std::promise<void> release;       ///< Fulfilled by the second participant.
    std::shared_future<void> ready = release.get_future().share(); ///< Diagnostic bounded wait.

    bool enter() noexcept
    {
        if (arrived.fetch_add(1) == 1)
        {
            release.set_value();
        }

        if (ready.wait_for(std::chrono::seconds{5}) != std::future_status::ready)
        {
            return false;
        }

        return true;
    } ///< Join both participants.
};

/// @brief Isolated task publishes its actual worker and optional original failure.
class test_task final : public renderer::recording_task
{
  public:
    bool fail = false;                  ///< Failure injection before successful publication.
    std::thread::id thread;             ///< Written only by the task and read after join.
    std::shared_ptr<overlap_gate> gate; ///< Optional controlled overlap.
  private:
    bool record() noexcept override
    {
        thread = std::this_thread::get_id();
        return (!gate || gate->enter()) && !fail;
    } ///< Simulate independent recording.
};

/// @brief Request cancellation from a completed recording body to test the post-body checkpoint.
class cancelling_task final : public renderer::recording_task
{
  public:
    std::stop_source stop; ///< Token shared with the injected dispatcher.
  private:
    bool record() noexcept override
    {
        return stop.request_stop();
    } ///< Complete native-style recording, then request cancellation.
};

/// @brief Failed recording is terminal even when a second caller retries the task.
TEST(recording_executor, preserves_first_recording_outcome)
{
    test_task task;
    task.fail = true;
    const auto initial = task.outcome();
    ASSERT_NE(initial.error_if(), nullptr);
    EXPECT_EQ(*initial.error_if(), renderer::recording_errc::incomplete);
    const auto failed = task.try_run();
    ASSERT_NE(failed.error_if(), nullptr);
    EXPECT_EQ(*failed.error_if(), renderer::recording_errc::failed);
    task.fail = false;
    const auto repeated = task.try_run();
    ASSERT_NE(repeated.error_if(), nullptr);
    EXPECT_EQ(*repeated.error_if(), renderer::recording_errc::already_started);
    const auto terminal = task.outcome();
    ASSERT_NE(terminal.error_if(), nullptr);
    EXPECT_EQ(*terminal.error_if(), renderer::recording_errc::failed);
}

/// @brief The injected pool executes tasks without coordinator-thread recording.
TEST(recording_executor, joins_existing_workers_and_enforces_exactly_once)
{
    jobs::job_system pool{2};
    executor adapter{pool.dispatcher()};
    test_task first, second;
    first.gate = std::make_shared<overlap_gate>();
    second.gate = first.gate;
    const std::array<renderer::recording_task*, 2> tasks{&first, &second};
    ASSERT_TRUE(adapter.execute(tasks).has_value());
    EXPECT_TRUE(first.outcome().has_value());
    EXPECT_TRUE(second.outcome().has_value());
    EXPECT_NE(first.thread, std::this_thread::get_id());
    EXPECT_NE(second.thread, std::this_thread::get_id());
    EXPECT_EQ(pool.statistics().workers, 2U);
    const auto duplicate = first.try_run();
    ASSERT_NE(duplicate.error_if(), nullptr);
    EXPECT_EQ(*duplicate.error_if(), renderer::recording_errc::already_started);
}

/// @brief Failures do not release borrowed task memory before sibling tasks terminate.
TEST(recording_executor, joins_siblings_before_returning_failure)
{
    jobs::job_system pool{2};
    executor adapter{pool.dispatcher()};
    test_task first, second;
    first.fail = true;
    const std::array<renderer::recording_task*, 2> tasks{&first, &second};
    const auto execution = adapter.execute(tasks);
    ASSERT_NE(execution.error_if(), nullptr);
    EXPECT_EQ(*execution.error_if(), renderer::recording_errc::failed);
    const auto result = first.outcome();
    ASSERT_NE(result.error_if(), nullptr);
    EXPECT_EQ(*result.error_if(), renderer::recording_errc::failed);
    EXPECT_TRUE(second.outcome().has_value());
}

/// @brief A stopped pool accepts no recording work and leaves tasks untouched.
TEST(recording_executor, rejects_stopped_pool_and_null_tasks)
{
    jobs::job_system pool{1};
    executor adapter{pool.dispatcher()};
    const std::array<renderer::recording_task*, 1> invalid{nullptr};
    const auto invalid_task = adapter.execute(invalid);
    ASSERT_NE(invalid_task.error_if(), nullptr);
    EXPECT_EQ(*invalid_task.error_if(), renderer::recording_errc::invalid_task);
    test_task task;
    const auto omitted = task.outcome();
    ASSERT_NE(omitted.error_if(), nullptr);
    EXPECT_EQ(*omitted.error_if(), renderer::recording_errc::incomplete);
    pool.shutdown();
    const std::array<renderer::recording_task*, 1> tasks{&task};
    const auto execution = adapter.execute(tasks);
    ASSERT_NE(execution.error_if(), nullptr);
    EXPECT_EQ(*execution.error_if(), renderer::recording_errc::stopped);
    EXPECT_EQ(task.thread, std::thread::id{});
}

/// @brief Worker callers must fail before admitting borrowed work whose join would be forbidden.
TEST(recording_executor, rejects_worker_before_admitting_recording)
{
    jobs::job_system pool{1};
    std::stop_source stop;
    stop.request_stop();
    executor adapter{pool.dispatcher().with_options({.cancellation = stop.get_token()})};
    test_task task;

    /// @brief Explicit borrowed inputs outlive the outer coordinator wait.
    struct input
    {
        executor* adapter;              ///< Adapter outlives the enclosing wait.
        renderer::recording_task* task; ///< Borrowed input kept alive through root completion.
        jobs::job_system* pool;         ///< Observe admission counts without blocking the worker.
    };

    auto outer = pool.dispatcher().run(
        "worker misuse", input{&adapter, &task, &pool},
        [](jobs::job_context&, input& data)
        {
            const std::array<renderer::recording_task*, 1> tasks{data.task};
            const auto before = data.pool->statistics().submitted;
            const auto execution = data.adapter->execute(tasks);
            ASSERT_NE(execution.error_if(), nullptr);
            EXPECT_EQ(*execution.error_if(), renderer::recording_errc::wrong_thread);
            EXPECT_EQ(data.pool->statistics().submitted, before);
        });
    ASSERT_TRUE(outer.wait_result().has_value());
    pool.wait_idle();
    EXPECT_EQ(task.thread, std::thread::id{});
}

/// @brief A completed native recording does not bypass a cancellation observed before joining.
TEST(recording_executor, observes_cancellation_after_recording_body)
{
    jobs::job_system pool{1};
    cancelling_task task;
    executor adapter{pool.dispatcher().with_options({.cancellation = task.stop.get_token()})};
    const std::array<renderer::recording_task*, 1> tasks{&task};
    const auto execution = adapter.execute(tasks);
    ASSERT_NE(execution.error_if(), nullptr);
    EXPECT_EQ(*execution.error_if(), renderer::recording_errc::cancelled);
    EXPECT_TRUE(task.outcome().has_value());
}

/// @brief Partial capacity failure joins accepted recordings before borrowed inputs return.
TEST(recording_executor, capacity_failure_joins_recordings_and_allows_recovery)
{
    jobs::job_system_options options;
    options.max_admission_records = 3;
    jobs::job_system pool{options};
    executor adapter{pool.dispatcher()};
    test_task first, second, third;
    const std::array<renderer::recording_task*, 3> tasks{&first, &second, &third};
    const auto execution = adapter.execute(tasks);
    ASSERT_NE(execution.error_if(), nullptr);
    EXPECT_EQ(*execution.error_if(), renderer::recording_errc::capacity_exceeded);
    EXPECT_TRUE(first.outcome().has_value());
    EXPECT_EQ(second.thread, std::thread::id{});
    EXPECT_EQ(third.thread, std::thread::id{});
    pool.wait_idle();
    EXPECT_EQ(pool.statistics().admission_records, 0U);
    const std::array<renderer::recording_task*, 1> retry{&second};
    ASSERT_TRUE(adapter.execute(retry).has_value());
    EXPECT_TRUE(second.outcome().has_value());
}
} // namespace atlas::renderer_jobs::tests
