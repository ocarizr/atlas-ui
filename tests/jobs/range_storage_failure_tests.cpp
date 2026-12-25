/** @file @brief Every worker-side range preparation allocation preserves the accepted prefix. */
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
/// @brief Empty callable whose copy exposes the allocation/exception boundary of client callables.
struct allocating_increment
{
    allocating_increment() = default; ///< Empty input still satisfies the capture-free contract.

    allocating_increment(const allocating_increment&)
    {
        auto* request = ::operator new(1);
        ::operator delete(request);
    } ///< Explicit allocation makes copy failure deterministic under the worker fault scope.

    allocating_increment(allocating_increment&&) = default; ///< Transfer already prepared input.
    allocating_increment&
    operator=(const allocating_increment&) = default;                  ///< Ordinary assignment.
    allocating_increment& operator=(allocating_increment&&) = default; ///< Ordinary assignment.

    void operator()(job_context&, std::span<int>& chunk) const
    {
        ++chunk.front();
    } ///< Same useful work.
};

/// @brief Arm only range preparation, not root binding or later accepted child bodies.
template <typename Function>
void exercise_range(job_context& context, std::span<int> values, std::size_t budget,
                    Function function)
{
    detail::range_payload<int, Function> payload{values, {1}, std::move(function)};
    const auto result = [&]
    {
        const allocation_fault fault{budget};
        return detail::run_ranges(context, payload);
    }();
    EXPECT_TRUE(result.has_value());
}
} // namespace

/// @brief Each allocation budget owns a fresh pool, output and overload accounting.
class range_storage_failure_tests : public testing::TestWithParam<std::tuple<bool, std::size_t>>
{
};

/// @brief Failure while buffering/preparing a chunk still publishes and joins the prepared prefix.
TEST_P(range_storage_failure_tests, preparation_failure_joins_prefix_and_reclaims_capacity)
{
#if defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL != 0
    GTEST_SKIP() << "Checked-STL proxy allocation can terminate in noexcept constructors; "
                    "run allocation-failure boundaries in Release or Release ASan";
#else
    std::array<int, 17> values{};
    job_system_options options;
    options.worker_count = 1;
    options.max_admission_records = 64;
    job_system pool{options};

    /// @brief Root owns the failure budget and borrows host output until its join completes.
    struct input
    {
        std::span<int> values; ///< Host storage outlives root and every admitted chunk.
        std::size_t budget;    ///< Worker-local allocation-failure boundary.
        bool copying;          ///< Exercise a potentially throwing client callable copy separately.
    };

    auto root = pool.dispatcher().run(
        "range", input{values, std::get<1>(GetParam()), std::get<0>(GetParam())},
        [](job_context& context, input& data)
        {
            if (data.copying)
            {
                exercise_range(context, data.values, data.budget, allocating_increment{});
            }
            else
            {
                exercise_range(
                    context, data.values, data.budget,
                    +[](job_context&, std::span<int>& chunk)
                    {
                        ++chunk.front();
                    });
            }
        });
    try
    {
        root.wait();
    }
    catch (const job_error& error)
    {
        EXPECT_EQ(error.failure().origin, root.id());
        EXPECT_EQ(error.failure().code, job_errc::legacy_exception);
        EXPECT_THROW(std::rethrow_exception(error.cause()), std::bad_alloc);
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
    EXPECT_EQ(pool.statistics().completed, 1 + written);
    if (std::get<1>(GetParam()) == 128)
    {
        EXPECT_EQ(written, values.size());
    }
    root = {};
    EXPECT_EQ(pool.statistics().admission_records, 0U);
#endif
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
#if defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL != 0
    GTEST_SKIP() << "Use unchecked STL to inject the exact task/marker/ready-node boundary";
#else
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
            bool rejected = false;
            {
                const allocation_fault fault{2}; // State and marker succeed; the ready node fails.
                try
                {
                    detail::range_access::submit(context, 1,
                                                 [&]
                                                 {
                                                     return std::move(request);
                                                 });
                }
                catch (const std::bad_alloc&)
                {
                    rejected = true;
                }
            }
            if (!rejected)
            {
                throw std::runtime_error{"Expected ready-node preparation failure"};
            }
        });
    EXPECT_NO_THROW(root.wait());
    pool.wait_idle();
    EXPECT_EQ(observed.load(), 3U); // One parent plus the failed child's two-record reservation.
    EXPECT_EQ(calls.load(), 0U);
    EXPECT_EQ(pool.statistics().admission_records, 1U);
    root = {};
    EXPECT_EQ(pool.statistics().admission_records, 0U);
#endif
}
} // namespace atlas::jobs::tests
