/** @file @brief Recording policy overrides retain worker-only execution and joined cleanup. */
#include <atlas/jobs/job_system.hpp>
#include <atlas/renderer_jobs/executor.hpp>
#include <gtest/gtest.h>
#include <thread>

namespace atlas::renderer_jobs::tests
{
/// @brief Exclusive result cells remain alive through the adapter's synchronous join.
class policy_task final : public renderer::recording_task
{
  public:
    std::thread::id thread; ///< Worker identity written by the recording body.
    bool fail = false;      ///< Failure prevents subsequent tasks in a single-task range.
  private:
    bool record() noexcept override
    {
        thread = std::this_thread::get_id();
        return !fail;
    } ///< Simulate one exclusive recording operation without a native device.
};

/// @brief One root suffices for several bounded callbacks under a one-record budget.
TEST(recording_range_policy, single_task_uses_one_record_and_preserves_worker_context)
{
    jobs::job_system_options limits;
    limits.max_admission_records = 1;
    jobs::job_system pool{limits};
    executor adapter{pool.dispatcher(), {1, jobs::range_execution::single_task}};
    std::array<policy_task, 3> work;
    const std::array<renderer::recording_task*, 3> tasks{&work[0], &work[1], &work[2]};
    ASSERT_TRUE(adapter.execute(tasks).has_value());
    for (auto& task : work)
    {
        EXPECT_TRUE(task.outcome().has_value());
        EXPECT_NE(task.thread, std::this_thread::get_id());
    }

    pool.wait_idle();
    EXPECT_EQ(pool.statistics().submitted, 1U);
    EXPECT_EQ(pool.statistics().admission_records, 0U);
}

/// @brief The first failure stops later serial recordings and releases the joined adapter state.
TEST(recording_range_policy, single_task_failure_suppresses_later_recordings)
{
    jobs::job_system pool{2};
    executor adapter{pool.dispatcher(), {1, jobs::range_execution::single_task}};
    policy_task first, second;
    first.fail = true;
    const std::array<renderer::recording_task*, 2> tasks{&first, &second};
    const auto execution = adapter.execute(tasks);
    ASSERT_NE(execution.error_if(), nullptr);
    EXPECT_EQ(*execution.error_if(), renderer::recording_errc::failed);
    const auto result = first.outcome();
    ASSERT_NE(result.error_if(), nullptr);
    EXPECT_EQ(*result.error_if(), renderer::recording_errc::failed);
    EXPECT_EQ(second.thread, std::thread::id{});
    EXPECT_EQ(pool.statistics().submitted, 1U);
}

/// @brief Invalid maximum callback size is rejected even before an empty execution.
TEST(recording_range_policy, rejects_zero_grain_before_admission)
{
    jobs::job_system pool{1};
    executor invalid{pool.dispatcher(), {0, jobs::range_execution::single_task}};
    EXPECT_FALSE(invalid.valid());
    const auto execution = invalid.execute({});
    ASSERT_NE(execution.error_if(), nullptr);
    EXPECT_EQ(*execution.error_if(), renderer::recording_errc::invalid_policy);
    EXPECT_EQ(pool.statistics().submitted, 0U);
}
} // namespace atlas::renderer_jobs::tests
