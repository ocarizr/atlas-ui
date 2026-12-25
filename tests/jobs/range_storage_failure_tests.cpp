/** @file @brief Every worker-side range preparation allocation preserves the accepted prefix. */
#include "../../libs/jobs/src/preparation_limit.hpp"
#include "allocation_faults.hpp"
#include <algorithm>
#include <array>
#include <atlas/jobs/job_system.hpp>
#include <atomic>
#include <gtest/gtest.h>

namespace atlas::jobs::tests
{
namespace
{
/// @brief Empty callable whose copy exposes the copy path of client callables.
struct copied_increment
{
    copied_increment() = default; ///< Empty input still satisfies the capture-free contract.

    copied_increment(const copied_increment&)
    {

    } ///< Nontrivial copy forces shared payload storage.

    copied_increment(copied_increment&&) = default; ///< Transfer already prepared input.
    copied_increment& operator=(const copied_increment&) = default; ///< Ordinary assignment.
    copied_increment& operator=(copied_increment&&) = default;      ///< Ordinary assignment.

    void operator()(job_context&, std::span<int>& chunk) const
    {
        ++chunk.front();
    } ///< Same useful work.
};

/// @brief Arm only range preparation, not root binding or later accepted child bodies.
template <typename Function>
job_result exercise_range(job_context& context, std::span<int> values, std::size_t budget,
                          Function function)
{
    detail::range_payload<int, Function> payload{values, {1}, std::move(function)};
    const detail::preparation_limit limit{budget};
    return detail::run_ranges(context, payload);
}
} // namespace

/// @brief Each allocation budget owns a fresh pool, output and overload accounting.
class range_storage_failure_tests : public testing::TestWithParam<std::tuple<bool, std::size_t>>
{
};

/// @brief Failure while buffering/preparing a chunk still publishes and joins the prepared prefix.
TEST_P(range_storage_failure_tests, preparation_failure_joins_prefix_and_reclaims_capacity)
{
    std::array<int, 64> values{};
    job_system_options options;
    options.worker_count = 1;
    options.max_admission_records = 160;
    job_system pool{options};

    /// @brief Root owns the failure budget and borrows host output until its join completes.
    struct input
    {
        std::span<int> values; ///< Host storage outlives root and every admitted chunk.
        std::size_t budget;    ///< Worker-local allocation-failure boundary.
        bool copying;          ///< Exercise a non-trivial client callable copy separately.
    };

    auto root = pool.dispatcher().run(
        "range", input{values, std::get<1>(GetParam()), std::get<0>(GetParam())},
        [](job_context& context, input& data) noexcept
        {
            if (data.copying)
            {
                return exercise_range(context, data.values, data.budget, copied_increment{});
            }
            else
            {
                return exercise_range(
                    context, data.values, data.budget,
                    +[](job_context&, std::span<int>& chunk)
                    {
                        ++chunk.front();
                    });
            }
        });
    const auto result = root.wait_result();
    EXPECT_EQ(result.has_value(), std::get<1>(GetParam()) == 128);
    if (const auto* failure = result.error_if())
    {
        EXPECT_EQ(failure->origin, root.id());
        EXPECT_EQ(failure->code, job_errc::storage_exhausted);
        EXPECT_EQ(root.failure_name(), "range");
    }

    pool.wait_idle();
    const auto first_unwritten = std::find(values.begin(), values.end(), 0);
    EXPECT_TRUE(std::all_of(values.begin(), first_unwritten,
                            [](int value)
                            {
                                return value == 1;
                            }));
    EXPECT_TRUE(std::all_of(first_unwritten, values.end(),
                            [](int value)
                            {
                                return value == 0;
                            }));
    const auto written = static_cast<std::size_t>(first_unwritten - values.begin());
    EXPECT_EQ(written, std::get<1>(GetParam()) / 2);
    EXPECT_EQ(pool.statistics().completed, 1 + written);
    if (std::get<1>(GetParam()) == 128)
    {
        EXPECT_EQ(written, values.size());
    }

    root = {};
    EXPECT_EQ(pool.statistics().admission_records, 0U);
}

INSTANTIATE_TEST_SUITE_P(all_preparation_boundaries, range_storage_failure_tests,
                         testing::Combine(testing::Bool(),
                                          testing::Range(std::size_t{0}, std::size_t{129})),
                         [](const testing::TestParamInfo<std::tuple<bool, std::size_t>>& info)
                         {
                             return std::string{std::get<0>(info.param) ? "copying_" : "pointer_"} +
                                    std::to_string(std::get<1>(info.param));
                         });

/// @brief Failed preparation remains charged through destruction of its partially owned payload.
TEST(range_storage_ownership_tests, failed_preparation_keeps_charge_through_payload_cleanup)
{
    std::atomic<std::size_t> observed{0}, calls{0};
    job_system_options options;
    options.worker_count = 1;
    options.max_admission_records = 64;
    job_system pool{options};

    /// @brief Reentrant observation verifies both charge lifetime and cleanup outside pool locks.
    struct cleanup_probe
    {
        job_system* pool;                   ///< Host runtime outlives all failed child storage.
        std::atomic<std::size_t>* observed; ///< Charge seen while rejected input still exists.
        std::atomic<std::size_t>* calls;    ///< A rejected child must never execute.

        ~cleanup_probe()
        {
            observed->store(pool->statistics().admission_records);
        } ///< Observe before release.
    };

    /// @brief Borrowed host observations remain alive through root completion and pool draining.
    struct input
    {
        job_system* pool; ///< Runtime used only for safe reentrant statistics observation.
        std::atomic<std::size_t>* observed; ///< Host-owned cleanup observation.
        std::atomic<std::size_t>* calls;    ///< Host-owned forbidden body counter.
    };

    auto root = pool.dispatcher().run(
        "parent", input{&pool, &observed, &calls},
        [](job_context& context, input& data)
        {
            auto owner = std::make_shared<cleanup_probe>(data.pool, data.observed, data.calls);
            detail::ready_task request{"child", [held = std::move(owner)](job_context&)
                                       {
                                           ++*held->calls;
                                           return job_result::success();
                                       }};
            const detail::preparation_limit limit{0}; // State and marker succeed, ready node fails.
            const auto result = detail::range_access::submit(context, 1,
                                                             [&]
                                                             {
                                                                 return std::move(request);
                                                             });
            ASSERT_NE(result.error_if(), nullptr);
            EXPECT_EQ(result.error_if()->code, job_errc::storage_exhausted);
        });
    EXPECT_TRUE(root.wait_result().has_value());
    pool.wait_idle();
    EXPECT_EQ(observed.load(), 3U); // One parent plus the failed child's two-record reservation.
    EXPECT_EQ(calls.load(), 0U);
    EXPECT_EQ(pool.statistics().admission_records, 1U);
    root = {};
    EXPECT_EQ(pool.statistics().admission_records, 0U);
}
} // namespace atlas::jobs::tests
