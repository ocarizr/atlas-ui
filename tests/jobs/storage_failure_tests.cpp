/** @file @brief Fail each origin-side preparation allocation without publishing partial work. */
#include "../../libs/jobs/src/coordinator_waiter.hpp"
#include "../../libs/jobs/src/preparation_limit.hpp"
#include "../../libs/jobs/src/task_state.hpp"
#include "../../libs/jobs/src/thread_identity.hpp"
#include "allocation_faults.hpp"
#include <atlas/jobs/job_system.hpp>
#include <gtest/gtest.h>

namespace atlas::jobs::tests
{
/// @brief Ordinary pending waits need no heap-owned auxiliary condition/mutex storage.
TEST(storage_allocation_tests, unprofiled_coordinator_wait_storage_does_not_allocate)
{
    const auto before = allocation_requests();
    detail::coordinator_waiter waiter{nullptr};
    EXPECT_EQ(allocation_requests(), before);
}

/// @brief Polling and waiting on a published typed failure only copy bounded diagnostic data.
TEST(storage_allocation_tests, retained_typed_failure_needs_no_observation_allocations)
{
    task_handle task;
    {
        job_system pool{1};
        task = pool.dispatcher().run("failure",
                                     [](job_context&) noexcept
                                     {
                                         return job_result::failure(
                                             job_failure{job_errc::callback_failed, 42});
                                     });
    }
    const auto before = allocation_requests();
    const auto polled = task.outcome();
    const auto waited = task.wait_result();
    const auto requests = allocation_requests() - before;
    ASSERT_NE(polled.error_if(), nullptr);
    ASSERT_NE(waited.error_if(), nullptr);
    EXPECT_EQ(polled.error_if()->detail, 42U);
    EXPECT_EQ(waited.error_if()->origin, task.id());
    EXPECT_EQ(requests, 0U);
}

/// @brief Empty links must not allocate sentinels before a dependency exists.
template <typename Chain> class empty_dependency_storage_tests : public testing::Test
{
};

/// @brief Both dependency directions must remain allocation-free when empty.
using dependency_chains =
    testing::Types<decltype(detail::task_state::subscribers),
                   decltype(detail::task_state::waits_for), detail::ready_queue>;
TYPED_TEST_SUITE(empty_dependency_storage_tests, dependency_chains);

/// @brief Retained roots pay only for populated metadata, regardless of toolchain list layout.
TYPED_TEST(empty_dependency_storage_tests, empty_chain_allocates_no_storage)
{
    const auto before = allocation_requests();
    TypeParam links;
    const auto after = allocation_requests();
    EXPECT_TRUE(links.empty());
    EXPECT_EQ(after, before);
}

/// @brief Empty submission scaffolding needs no list heads before dependency/parent use is known.
TEST(storage_allocation_tests, empty_submission_does_not_allocate_link_lists)
{
    auto before = allocation_requests();
    std::vector<std::shared_ptr<detail::task_state>> owners;
    const auto vector_requests = allocation_requests() - before;
    before = allocation_requests();
    detail::task_submission prepared;
    const auto prepared_requests = allocation_requests() - before;
    EXPECT_EQ(prepared_requests, vector_requests);
}

/// @brief Binding small borrowed/scalar inputs should not allocate a shared payload object.
TEST(storage_allocation_tests, small_trivial_task_binding_does_not_allocate)
{
    const auto before = allocation_requests();
    auto body = detail::bind_job(std::uint64_t{42},
                                 [](job_context&, std::uint64_t&)
                                 {
                                 });
    const auto requests = allocation_requests() - before;
    EXPECT_TRUE(static_cast<bool>(body));
    EXPECT_EQ(requests, 0U);
}

/// @brief A range root's span, policy and capture-free callback fit the validated inline budget.
TEST(storage_allocation_tests, five_word_trivial_binding_does_not_allocate)
{
    const auto before = allocation_requests();
    auto body = detail::bind_job(
        std::array<std::uintptr_t, 5>{},
        +[](job_context&, std::array<std::uintptr_t, 5>&)
        {
        });
    const auto requests = allocation_requests() - before;
    EXPECT_TRUE(static_cast<bool>(body));
    EXPECT_EQ(requests, 0U);
}

/// @brief Direct-task capacity ownership resides in already required task/cycle storage.
TEST(storage_allocation_tests, bounded_roots_need_no_separate_heap_lease)
{
    std::array<std::size_t, 2> requests{};
    for (std::size_t index = 0; index < requests.size(); ++index)
    {
        job_system_options options;
        options.worker_count = 1;
        options.max_admission_records = index ? 64 : 0;
        job_system pool{options};
        auto jobs = pool.dispatcher();
        EXPECT_TRUE(jobs.fence("warm", {}).wait_result().has_value());
        pool.wait_idle();
        const auto before = allocation_requests();
        auto task = jobs.fence("root", {});
        requests[index] = allocation_requests() - before;
        EXPECT_TRUE(task.wait_result().has_value());
        pool.wait_idle();
        task = {};
        EXPECT_EQ(pool.statistics().admission_records, 0U);
    }

    EXPECT_EQ(requests[1], requests[0]);
}

/// @brief Single-task range roots need the same origin allocations as an ordinary borrowed root.
TEST(storage_allocation_tests, range_root_does_not_allocate_a_duplicate_label_or_payload)
{
    std::array<int, 2> values{};
    const auto function = +[](job_context&, std::span<int>&)
    {
    };
    using payload_type = detail::range_payload<int, decltype(function)>; ///< Actual built-in root.
    // Bind the actual root payload without counting checked-STL string proxies
    // created by the public API's extra forwarding level.
    EXPECT_LE(sizeof(payload_type), 5 * sizeof(void*));
    const auto before = allocation_requests();
    auto body = detail::bind_job(payload_type{values, {1}, function},
                                 &detail::run_ranges<int, decltype(function)>);
    const auto requests = allocation_requests() - before;
    EXPECT_TRUE(static_cast<bool>(body));
    EXPECT_EQ(requests, 0U);
}

/// @brief Completion delivery needs source ownership, not a separate scalar-payload allocation.
TEST(storage_allocation_tests, small_trivial_callback_binding_does_not_allocate)
{
    job_system pool{1};
    auto source = pool.dispatcher().fence("source", {});
    EXPECT_TRUE(source.wait_result().has_value());
    pool.wait_idle();
    const auto before = allocation_requests();
    auto body = detail::bind_callback(completion_event::complete, source, std::uint64_t{42},
                                      [](job_context&, const task_handle&, std::uint64_t&)
                                      {
                                      });
    const auto requests = allocation_requests() - before;
    EXPECT_TRUE(static_cast<bool>(body));
    EXPECT_EQ(requests, 0U);
}

/// @brief Plain task origin identity must not initialize a callback mailbox registry on a new
/// thread.
TEST(storage_allocation_tests, fresh_origin_identity_does_not_allocate_callback_registry)
{
    std::size_t startup = 0, after = 0;
    std::uint64_t token = 0;
    {
        std::jthread origin{[&]
                            {
                                startup = allocation_requests();
                                token = detail::current_thread_identity();
                                after = allocation_requests();
                            }};
    }
    EXPECT_GT(token, 0U);
    EXPECT_EQ(startup, 0U);
    EXPECT_EQ(after, 0U);
}

/// @brief An empty prerequisite set needs no deduplication index or dynamic predecessor storage.
TEST(storage_allocation_tests, roots_avoid_empty_dependency_index)
{
    job_system pool{1};
    auto jobs = pool.dispatcher();
    const auto source = jobs.fence("warm", {});
    EXPECT_TRUE(source.wait_result().has_value());
    pool.wait_idle();
    auto before = allocation_requests();
    auto root = jobs.fence("root", std::span<const task_handle>{});
    const auto root_requests = allocation_requests() - before;
    EXPECT_TRUE(root.wait_result().has_value());
    pool.wait_idle();
    before = allocation_requests();
    auto dependent = jobs.fence("next", std::span{&source, 1});
    const auto dependent_requests = allocation_requests() - before;
    EXPECT_TRUE(dependent.wait_result().has_value());
    // An edge needs only its successor and cycle nodes, without empty container allocations.
    EXPECT_EQ(dependent_requests, root_requests + 2);
}

/// @brief Reentrant observation during payload destruction detects cleanup under scheduler locks.
struct cleanup
{
    job_system* pool;       ///< Runtime remains alive through all payload destruction.
    std::size_t* destroyed; ///< Origin-owned destruction count, observed after joined cleanup.
    std::size_t* called;    ///< Origin-owned callback/body count.

    ~cleanup()
    {
        (void)pool->statistics();
        ++*destroyed;
    } ///< Retire user data without holding a scheduler lock.
};

/// @brief Cover one-edge job preparation and optional notification delivery preparation separately.
class storage_failure_tests : public testing::TestWithParam<std::tuple<bool, int>>
{
};

/// @brief All accepted work joins; rejected work releases reservations and never executes its body.
TEST_P(storage_failure_tests, preparation_failure_releases_input_and_preserves_source)
{
    const auto [callback, budget] = GetParam();
    job_system_options options;
    options.worker_count = 1;
    options.max_admission_records = 64;
    job_system pool{options};
    const auto jobs = pool.dispatcher();
    auto source = jobs.fence("source", {});
    EXPECT_TRUE(source.wait_result().has_value());
    pool.wait_idle();
    std::size_t destroyed = 0, called = 0;
    auto data = std::make_shared<cleanup>();
    data->pool = &pool;
    data->destroyed = &destroyed;
    data->called = &called;
    const std::weak_ptr<cleanup> borrowed = data;
    task_handle result;
    {
        const detail::preparation_limit limit{static_cast<std::size_t>(budget)};
        result = callback ? jobs.callbacks().on_complete(
                                source, "notification", std::move(data),
                                [](job_context&, const task_handle&, std::shared_ptr<cleanup>& held)
                                {
                                    ++*held->called;
                                })
                          : jobs.try_after(source, "dependent", std::move(data),
                                           [](job_context&, std::shared_ptr<cleanup>& held)
                                           {
                                               ++*held->called;
                                           });
    }
    const auto admission = result.admission();
    const bool rejected = !admission.has_value();
    EXPECT_EQ(rejected, budget < (callback ? 4 : 3));
    if (const auto* failure = admission.error_if())
    {
        EXPECT_EQ(failure->code, job_errc::storage_exhausted);
    }

    if (!rejected)
    {
        EXPECT_TRUE(result.wait_result().has_value());
    }

    pool.wait_idle();
    result = {};
    EXPECT_EQ(pool.statistics().submitted, rejected ? 1U : 2U);
    EXPECT_EQ(pool.statistics().admission_records, 1U);
    EXPECT_EQ(called, rejected ? 0U : 1U);
    EXPECT_EQ(destroyed, 1U);
    EXPECT_TRUE(borrowed.expired());
    EXPECT_TRUE(source.wait_result().has_value());
    EXPECT_EQ(source.status(), job_status::succeeded);
    if (budget == 4)
    {
        EXPECT_FALSE(rejected);
    }

    if (budget == 0)
    {
        EXPECT_TRUE(rejected);
    }

    source = {};
    EXPECT_EQ(pool.statistics().admission_records, 0U);
}

INSTANTIATE_TEST_SUITE_P(boundaries, storage_failure_tests,
                         testing::Combine(testing::Bool(), testing::Range(0, 5)),
                         [](const testing::TestParamInfo<std::tuple<bool, int>>& info)
                         {
                             return std::string{std::get<0>(info.param) ? "notification_"
                                                                        : "dependency_"} +
                                    std::to_string(std::get<1>(info.param));
                         });
} // namespace atlas::jobs::tests
