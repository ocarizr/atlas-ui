/** @file @brief Fail each origin-side preparation allocation without publishing partial work. */
#include "../../libs/jobs/src/task_state.hpp"
#include "../../libs/jobs/src/thread_identity.hpp"
#include "allocation_faults.hpp"
#include <atlas/jobs/job_system.hpp>
#include <gtest/gtest.h>

namespace atlas::jobs::tests
{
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

/// @brief Completion delivery needs source ownership, not a separate scalar-payload allocation.
TEST(storage_allocation_tests, small_trivial_callback_binding_does_not_allocate)
{
    job_system pool{1};
    auto source = pool.dispatcher().fence("source", {});
    source.wait();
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
    source.wait();
    pool.wait_idle();
    auto before = allocation_requests();
    auto root = jobs.fence("root", std::span<const task_handle>{});
    const auto root_requests = allocation_requests() - before;
    root.wait();
    pool.wait_idle();
    before = allocation_requests();
    auto dependent = jobs.fence("next", std::span{&source, 1});
    const auto dependent_requests = allocation_requests() - before;
    dependent.wait();
    before = allocation_requests();
    std::list<detail::dependency_link> links, retired;
    const auto link_heads = allocation_requests() - before;
    // An edge needs two link-list heads plus successor and cycle nodes; roots need neither head.
    EXPECT_EQ(dependent_requests, root_requests + 2 + link_heads);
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
#if defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL != 0
    GTEST_SKIP() << "Checked-STL proxy allocation can terminate in noexcept constructors; "
                    "run allocation-failure boundaries in Release or Release ASan";
#else
    const auto [callback, budget] = GetParam();
    job_system_options options;
    options.worker_count = 1;
    options.max_admission_records = 64;
    job_system pool{options};
    const auto jobs = pool.dispatcher();
    auto source = jobs.fence("source", {});
    source.wait();
    pool.wait_idle();
    std::size_t destroyed = 0, called = 0;
    auto data = std::make_shared<cleanup>();
    data->pool = &pool;
    data->destroyed = &destroyed;
    data->called = &called;
    const std::weak_ptr<cleanup> borrowed = data;
    bool rejected = false;
    task_handle result;
    try
    {
        const allocation_fault fault{static_cast<std::size_t>(budget)};
        result = callback ? jobs.callbacks().on_complete(
                                source, "notification", std::move(data),
                                [](job_context&, const task_handle&, std::shared_ptr<cleanup>& held)
                                {
                                    ++*held->called;
                                })
                          : jobs.after(source, "dependent", std::move(data),
                                       [](job_context&, std::shared_ptr<cleanup>& held)
                                       {
                                           ++*held->called;
                                       });
    }
    catch (const std::bad_alloc&)
    {
        rejected = true;
    }

    if (!rejected)
    {
        EXPECT_NO_THROW(result.wait());
    }

    pool.wait_idle();
    result = {};
    EXPECT_EQ(pool.statistics().submitted, rejected ? 1U : 2U);
    EXPECT_EQ(pool.statistics().admission_records, 1U);
    EXPECT_EQ(called, rejected ? 0U : 1U);
    EXPECT_EQ(destroyed, 1U);
    EXPECT_TRUE(borrowed.expired());
    EXPECT_NO_THROW(source.wait());
    EXPECT_EQ(source.status(), job_status::succeeded);
    if (budget == 39)
    {
        EXPECT_FALSE(rejected);
    }
    if (budget == 0)
    {
        EXPECT_TRUE(rejected);
    }

    source = {};
    EXPECT_EQ(pool.statistics().admission_records, 0U);
#endif
}

INSTANTIATE_TEST_SUITE_P(boundaries, storage_failure_tests,
                         testing::Combine(testing::Bool(), testing::Range(0, 40)),
                         [](const testing::TestParamInfo<std::tuple<bool, int>>& info)
                         {
                             return std::string{std::get<0>(info.param) ? "notification_"
                                                                        : "dependency_"} +
                                    std::to_string(std::get<1>(info.param));
                         });
} // namespace atlas::jobs::tests
