/** @file @brief Explicit range execution preserves grains, worker context and scope ownership. */
#include "job_system_fixture.hpp"

#include <array>
#include <numeric>
#include <thread>
#include <vector>

namespace atlas::jobs::tests
{
/// @brief Borrow a submission flag without making the tested range a multilevel pointer.
struct submission_flag
{
    bool* returned; ///< Parent publishes this flag after the attached range API returns.
};

/// @brief Borrow a cancellation source retained through the range scope.
struct cancellation_input
{
    std::stop_source* stop; ///< First chunk requests cancellation for the remaining chunks.
};

/// @brief Boundary sizes exercise empty, exact and partial logical chunks.
class range_policy_tests : public testing::TestWithParam<std::size_t>
{
};

/// @brief A single scheduled body visits disjoint grains in order on a worker.
TEST_P(range_policy_tests, single_task_preserves_grain_and_worker_context)
{
    const auto coordinator = std::this_thread::get_id();
    auto values = std::vector<int>(GetParam());
    job_system system{2};
    auto root = system.dispatcher().parallel_for(
        "single", std::span<int>{values}, range_policy{8, range_execution::single_task},
        [](job_context& context, std::span<int> chunk)
        {
            EXPECT_LE(chunk.size(), 8U);
            EXPECT_EQ(context.priority(), job_priority::normal);
            for (auto& value : chunk)
            {
                ++value;
            }
        });
    EXPECT_TRUE(root.wait_result().has_value());
    EXPECT_EQ(values, std::vector<int>(GetParam(), 1));
    EXPECT_EQ(system.statistics().submitted, 1U);
    // The thread check uses a separate const range so its callback remains capture-free.
    std::array ids{coordinator};
    EXPECT_TRUE(system.dispatcher()
                    .parallel_for("worker", std::span<const std::thread::id>{ids},
                                  range_policy{1, range_execution::single_task},
                                  [](job_context&, std::span<const std::thread::id> chunk)
                                  {
                                      EXPECT_NE(std::this_thread::get_id(), chunk.front());
                                  })
                    .wait_result()
                    .has_value());
}

INSTANTIATE_TEST_SUITE_P(boundaries, range_policy_tests, testing::Values(0U, 1U, 7U, 8U, 9U, 257U));

/// @brief Explicit chunk fan-out retains the legacy observable task count.
TEST_P(range_policy_tests, explicit_chunks_preserve_legacy_dispatch)
{
    auto values = std::vector<int>(GetParam());
    job_system system{2};
    auto root = system.dispatcher().parallel_for("chunks", std::span<int>{values}, range_policy{8},
                                                 [](job_context&, std::span<int> chunk)
                                                 {
                                                     EXPECT_LE(chunk.size(), 8U);
                                                     for (auto& value : chunk)
                                                     {
                                                         ++value;
                                                     }
                                                 });
    EXPECT_TRUE(root.wait_result().has_value());
    EXPECT_EQ(values, std::vector<int>(GetParam(), 1));
    const auto children = GetParam() <= 8 ? 0 : 1 + (GetParam() - 1) / 8;
    EXPECT_EQ(system.statistics().submitted, 1 + children);
}

/// @brief An attached single-task range is queued instead of running inside its submitter.
TEST(range_policy_lifecycle_tests, attached_range_submission_is_asynchronous)
{
    bool returned = false;
    std::array<submission_flag, 9> values{};
    values.fill({&returned});
    job_system system{1};
    EXPECT_TRUE(system.dispatcher()
                    .run("parent", std::span<submission_flag>{values},
                         [](job_context& context, auto& input)
                         {
                             context.parallel_for("single", input,
                                                  range_policy{2, range_execution::single_task},
                                                  [](job_context&, std::span<submission_flag> chunk)
                                                  {
                                                      EXPECT_TRUE(*chunk.front().returned);
                                                  });
                             *input.front().returned = true;
                         })
                    .wait_result()
                    .has_value());
    EXPECT_TRUE(returned);
}

/// @brief Invalid policies are rejected before even an empty root can be admitted.
TEST(range_policy_validation_tests, invalid_options_do_not_submit)
{
    job_system system{1};
    const auto callback = [](job_context&, std::span<int>)
    {
        FAIL();
    };
    const auto grain_task = system.dispatcher().parallel_for(
        "zero", std::span<int>{}, range_policy{0, range_execution::single_task}, callback);
    const auto grain_result = grain_task.outcome();
    ASSERT_NE(grain_result.error_if(), nullptr);
    EXPECT_EQ(grain_result.error_if()->code, job_errc::invalid_range);
    // Deliberately supply an invalid external policy value to verify submission validation.
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    const auto invalid = static_cast<range_execution>(255);
    const auto mode_task = system.dispatcher().parallel_for("mode", std::span<int>{},
                                                            range_policy{1, invalid}, callback);
    const auto mode_result = mode_task.outcome();
    ASSERT_NE(mode_result.error_if(), nullptr);
    EXPECT_EQ(mode_result.error_if()->code, job_errc::invalid_range);
    void (*null_callback)(job_context&, std::span<int>) = nullptr;
    const auto null_task = system.dispatcher().parallel_for(
        "null", std::span<int>{}, range_policy{1, range_execution::single_task}, null_callback);
    const auto null_result = null_task.outcome();
    ASSERT_NE(null_result.error_if(), nullptr);
    EXPECT_EQ(null_result.error_if()->code, job_errc::invalid_callback);
    EXPECT_EQ(system.statistics().submitted, 0U);
}

/// @brief Serial chunks stop on the first failure and report their scheduled scope.
TEST(range_policy_failure_tests, failure_keeps_partial_writes_and_stops_later_chunks)
{
    std::array<int, 9> values{};
    std::iota(values.begin(), values.end(), 0);
    job_system system{1};
    auto root = system.dispatcher().parallel_for(
        "single", std::span<int>{values}, range_policy{2, range_execution::single_task},
        [](job_context&, std::span<int> chunk) noexcept
        {
            if (chunk.front() == 2)
            {
                return job_result::failure(job_failure{job_errc::callback_failed, 1});
            }

            for (auto& value : chunk)
            {
                value += 10;
            }

            return job_result::success();
        });
    const auto failure = root.wait_result();
    ASSERT_NE(failure.error_if(), nullptr);
    EXPECT_EQ(failure.error_if()->code, job_errc::callback_failed);
    EXPECT_EQ(root.failure_name(), "single");

    EXPECT_EQ(values, (std::array<int, 9>{10, 11, 2, 3, 4, 5, 6, 7, 8}));
    EXPECT_EQ(system.statistics().submitted, 1U);
}

/// @brief Cancellation requested by one chunk suppresses the next logical chunk.
TEST(range_policy_failure_tests, cancellation_is_checked_between_chunks)
{
    std::stop_source stop;
    std::array<cancellation_input, 9> values{};
    values.fill({&stop});
    job_system system{1};
    auto root = system.dispatcher()
                    .with_options({.cancellation = stop.get_token()})
                    .parallel_for("single", std::span<cancellation_input>{values},
                                  range_policy{2, range_execution::single_task},
                                  [](job_context&, std::span<cancellation_input> chunk)
                                  {
                                      EXPECT_FALSE(chunk.front().stop->stop_requested());
                                      chunk.front().stop->request_stop();
                                  });
    EXPECT_FALSE(root.wait_result().has_value());
    EXPECT_EQ(root.status(), job_status::cancelled);
    EXPECT_EQ(system.statistics().submitted, 1U);
}

/// @brief Single-task ranges need only root capacity and release it after handle cleanup.
TEST(range_policy_lifecycle_tests, one_record_executes_all_chunks)
{
    std::array<int, 9> values{};
    job_system_options options;
    options.worker_count = 1;
    options.max_admission_records = 1;
    job_system system{options};
    auto root = system.dispatcher().parallel_for("single", std::span<int>{values},
                                                 range_policy{2, range_execution::single_task},
                                                 [](job_context&, std::span<int> chunk)
                                                 {
                                                     for (auto& value : chunk)
                                                     {
                                                         ++value;
                                                     }
                                                 });
    EXPECT_TRUE(root.wait_result().has_value());
    EXPECT_EQ(values, (std::array<int, 9>{1, 1, 1, 1, 1, 1, 1, 1, 1}));
    const auto refused = system.dispatcher()
                             .try_parallel_for("rejected", std::span<int>{values},
                                               range_policy{2, range_execution::single_task},
                                               [](job_context&, std::span<int>)
                                               {
                                                   FAIL();
                                               })
                             .admission();
    ASSERT_NE(refused.error_if(), nullptr);
    EXPECT_EQ(refused.error_if()->code, job_errc::capacity_exceeded);
    system.wait_idle();
    root = {};
    EXPECT_EQ(system.statistics().admission_records, 0U);
}

/// @brief An attached range joins descendants before releasing its parent's owned vector.
TEST(range_policy_lifecycle_tests, attached_single_task_joins_callback_children)
{
    auto values = std::make_shared<std::vector<int>>(9);
    job_system system{1};
    auto owner = system.dispatcher().run(
        "owner", values,
        [](job_context& context, auto& data)
        {
            context.parallel_for("single", std::span{*data},
                                 range_policy{2, range_execution::single_task},
                                 [](job_context& inner, std::span<int> chunk)
                                 {
                                     inner.spawn("descendant", chunk,
                                                 [](job_context&, std::span<int>& part)
                                                 {
                                                     for (auto& value : part)
                                                     {
                                                         ++value;
                                                     }
                                                 });
                                 });
        });
    EXPECT_TRUE(owner.wait_result().has_value());
    EXPECT_EQ(*values, std::vector<int>(9, 1));
}
} // namespace atlas::jobs::tests
