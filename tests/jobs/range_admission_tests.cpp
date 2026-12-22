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
    root.wait();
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
        EXPECT_THROW(root.wait(), job_error);
        EXPECT_THROW(std::rethrow_exception(root.exception()), job_capacity_exceeded);
    }
    else
    {
        EXPECT_NO_THROW(root.wait());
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
                              [](job_context& context, std::span<int>& output)
                              {
                                  auto& runtime = *detail::current_scheduler;
                                  {
                                      const std::lock_guard lock{runtime.mutex};
                                      runtime.next_task_id =
                                          std::numeric_limits<std::uint64_t>::max() - 2;
                                  }
                                  detail::range_payload<int, decltype(&increment_range)> payload{
                                      output, {1}, &increment_range};
                                  EXPECT_TRUE(detail::run_ranges(context, payload).has_value());
                              });
    EXPECT_THROW(root.wait(), job_error);
    EXPECT_THROW(std::rethrow_exception(root.exception()), std::overflow_error);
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
