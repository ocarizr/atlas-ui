/** @file @brief Bounded ready-range publication amortizes locks without changing chunk semantics.
 */
#include "../../libs/jobs/src/execution_context.hpp"
#include "../../libs/jobs/src/scheduler_state.hpp"
#include "job_system_fixture.hpp"

namespace atlas::jobs::tests
{
namespace
{
/// @brief Keep the test body identical across the direct and grouped publication paths.
void increment_range(job_context&, std::span<int>& values)
{
    for (auto& value : values)
    {
        ++value;
    }
}
} // namespace

/// @brief Checked roots preserve the cause of refusal and never enqueue rejected callbacks.
TEST(range_admission_tests, checked_submission_distinguishes_full_stopped_and_invalid)
{
    job_system_options options;
    options.max_admission_records = 1;
    job_system pool{options};
    const auto jobs = pool.dispatcher();
    std::array<int, 1> values{};
    const auto submit = [&]
    {
        return jobs.try_parallel_for("checked", std::span<int>{values}, range_policy{1},
                                     &increment_range);
    };
    auto retained = submit();
    ASSERT_TRUE(retained.admission().has_value());
    ASSERT_TRUE(retained.wait_result().has_value());
    const auto refused = submit();
    const auto admission = refused.admission();
    ASSERT_NE(admission.error_if(), nullptr);
    EXPECT_EQ(admission.error_if()->code, job_errc::capacity_exceeded);
    const auto replay = refused.wait_result();
    ASSERT_NE(replay.error_if(), nullptr);
    EXPECT_EQ(replay.error_if()->code, job_errc::capacity_exceeded);
    retained = {};
    pool.wait_idle();
    EXPECT_EQ(pool.statistics().admission_records, 0U);
    const auto invalid =
        jobs.try_parallel_for("", std::span<int>{values}, 1, &increment_range).admission();
    ASSERT_NE(invalid.error_if(), nullptr);
    EXPECT_EQ(invalid.error_if()->code, job_errc::invalid_name);
    pool.shutdown();
    const auto stopped = submit().admission();
    ASSERT_NE(stopped.error_if(), nullptr);
    EXPECT_EQ(stopped.error_if()->code, job_errc::stopped);
    EXPECT_EQ(values.front(), 1);
    EXPECT_EQ(pool.statistics().submitted, 1U);
    EXPECT_EQ(pool.statistics().admission_records, 0U);
}

/// @brief The checked attached overload reports refusal to its parent before any range runs.
TEST(range_admission_tests, checked_child_range_declines_before_access)
{
    job_system_options options;
    options.max_admission_records = 1;
    job_system pool{options};
    std::array<int, 1> input{};
    const auto root = pool.dispatcher().try_run(
        "root", std::span<int>{input},
        [](job_context& context, std::span<int>& values) noexcept
        {
            return context.try_parallel_for("child", values, 1, &increment_range).admission();
        });
    const auto result = root.wait_result();
    ASSERT_NE(result.error_if(), nullptr);
    EXPECT_EQ(result.error_if()->code, job_errc::capacity_exceeded);
    EXPECT_EQ(pool.statistics().submitted, 1U);
    EXPECT_EQ(input.front(), 0);
}

/// @brief An expired dispatcher rejects work without publishing a callback.
TEST(range_admission_tests, checked_roots_outlive_their_pool)
{
    const auto expired = job_system{1}.dispatcher();
    const auto rejected = expired
                              .try_run("expired",
                                       [](job_context&)
                                       {
                                           ADD_FAILURE();
                                       })
                              .admission();
    ASSERT_NE(rejected.error_if(), nullptr);
    EXPECT_EQ(rejected.error_if()->code, job_errc::stopped);
}

/// @brief Seventeen ready chunks acquire the publication mutex once per bounded group of eight.
TEST(range_admission_tests, ready_range_publication_amortizes_lock_acquisitions)
{
    job_system_options options;
    options.worker_count = 1;
    options.profile_scheduler = true;
    std::array<int, 17> values{};
    auto result = std::make_shared<std::promise<std::uint64_t>>();
    auto observed = result->get_future();
    job_system pool{options};

    /// @brief Host input and observation remain owned until all child scopes retire.
    struct input
    {
        std::span<int> values; ///< Host storage outlives the root's join.
        std::shared_ptr<std::promise<std::uint64_t>> result; ///< Safe early-exit observation.
    };

    auto root = pool.dispatcher().run(
        "batch", input{values, result},
        [](job_context& context, input& data)
        {
            detail::range_payload<int, decltype(&increment_range)> payload{
                data.values, {1}, &increment_range};
            auto& count = detail::current_scheduler->profile
                              ->metrics[static_cast<std::size_t>(scheduler_metric::lock_wait)]
                              .count;
            const auto before = count.load(std::memory_order_relaxed);
            EXPECT_TRUE(detail::run_ranges(context, payload).has_value());
            data.result->set_value(count.load(std::memory_order_relaxed) - before);
        });
    ASSERT_EQ(observed.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    EXPECT_EQ(observed.get(), 3U);
    EXPECT_TRUE(root.wait_result().has_value());
    EXPECT_EQ(values, (std::array<int, 17>{1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}));
    EXPECT_EQ(pool.statistics().completed, 18U);
}

/// @brief Capacity boundaries on either side of a publication group retain a deterministic prefix.
class range_capacity_tests : public testing::TestWithParam<std::size_t>
{
};

/// @brief Every accepted chunk joins, rejected work remains untouched and charges drain completely.
TEST_P(range_capacity_tests, partial_admission_preserves_the_accepted_prefix)
{
    constexpr std::size_t chunks = 17;
    std::array<int, chunks> values{};
    job_system_options options;
    options.worker_count = 1;
    options.max_admission_records = GetParam();
    job_system pool{options};
    auto root =
        pool.dispatcher().parallel_for("capacity", std::span<int>{values}, 1, &increment_range);
    const auto accepted = std::min(chunks, (GetParam() - 1) / 2);
    if (accepted < chunks)
    {
        EXPECT_FALSE(root.wait_result().has_value());
        const auto root_result = root.outcome();
        ASSERT_NE(root_result.error_if(), nullptr);
        EXPECT_EQ(root_result.error_if()->code, job_errc::capacity_exceeded);
        EXPECT_EQ(pool.statistics().admission_rejected, 1U);
    }
    else
    {
        EXPECT_TRUE(root.wait_result().has_value());
    }

    for (std::size_t index = 0; index < chunks; ++index)
    {
        EXPECT_EQ(values[index], index < accepted ? 1 : 0) << index;
    }

    pool.wait_idle();
    EXPECT_EQ(pool.statistics().completed, 1 + accepted);
    root = {};
    EXPECT_EQ(pool.statistics().admission_records, 0U);
}

INSTANTIATE_TEST_SUITE_P(group_boundaries, range_capacity_tests,
                         testing::Values(3U, 5U, 17U, 19U, 33U, 35U));

/// @brief Identity exhaustion in a group preserves and joins the earlier valid publication prefix.
TEST(range_admission_tests, identity_exhaustion_joins_the_published_prefix)
{
    std::array<int, 17> values{};
    job_system_options options;
    options.worker_count = 1;
    options.max_admission_records = 64;
    job_system pool{options};
    auto root =
        pool.dispatcher().run("identity", std::span<int>{values},
                              [](job_context& context, std::span<int>& output) noexcept
                              {
                                  auto& runtime = *detail::current_scheduler;
                                  {
                                      const std::lock_guard lock{runtime.mutex};
                                      runtime.next_task_id =
                                          std::numeric_limits<std::uint64_t>::max() - 2;
                                  }
                                  detail::range_payload<int, decltype(&increment_range)> payload{
                                      output, {1}, &increment_range};
                                  return detail::run_ranges(context, payload);
                              });
    EXPECT_FALSE(root.wait_result().has_value());
    const auto root_result = root.outcome();
    ASSERT_NE(root_result.error_if(), nullptr);
    EXPECT_EQ(root_result.error_if()->code, job_errc::identity_exhausted);
    EXPECT_EQ(values[0], 1);
    EXPECT_EQ(values[1], 1);
    EXPECT_TRUE(std::all_of(values.begin() + 2, values.end(),
                            [](int value)
                            {
                                return value == 0;
                            }));
    pool.wait_idle();
    EXPECT_EQ(pool.statistics().completed, 3U);
    root = {};
    EXPECT_EQ(pool.statistics().admission_records, 0U);
}
} // namespace atlas::jobs::tests
