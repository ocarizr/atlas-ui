/** @file @brief Compact task metadata invariants and dependency preparation without publication. */
#include "../../libs/jobs/src/scheduler_state.hpp"
#include <gtest/gtest.h>

namespace atlas::jobs::tests
{
/// @brief Late callback validation needs a stable scalar, not per-task shared thread ownership.
TEST(task_storage_tests, origin_identity_is_a_nonowning_scalar)
{
    EXPECT_EQ(sizeof(decltype(detail::task_state::creator_thread)), sizeof(std::uint64_t));
}

/// @brief Scope registration keeps only an immutable parent identity after execution.
TEST(task_storage_tests, creator_scope_is_a_nonowning_scalar)
{
    EXPECT_EQ(sizeof(decltype(detail::task_state::creator)), sizeof(std::uint64_t));
}

/// @brief Sources remain eligible for late registration without owning notification delivery state.
TEST(task_storage_tests, ordinary_task_storage_has_no_notification_record)
{
    detail::task_state task;
    EXPECT_FALSE(task.notification);
    EXPECT_FALSE(task.delivery_abandoned());
    EXPECT_FALSE(task.caller_thread());
}

/// @brief Exhausted tokens remain exhausted rather than wrapping into an earlier origin.
TEST(task_storage_tests, thread_identity_exhaustion_never_reuses_a_token)
{
    std::atomic<std::uint64_t> next{std::numeric_limits<std::uint64_t>::max() - 1};
    EXPECT_EQ(detail::reserve_thread_identity(next), std::numeric_limits<std::uint64_t>::max() - 1);
    EXPECT_FALSE(detail::reserve_thread_identity(next).has_value());
    EXPECT_FALSE(detail::reserve_thread_identity(next).has_value());
    EXPECT_EQ(next.load(), std::numeric_limits<std::uint64_t>::max());
}

/// @brief A replacement origin cannot adopt old sources even if the OS recycles its thread ID.
TEST(task_storage_tests, exited_origin_tokens_are_not_reused)
{
    std::array<std::uint64_t, 32> tokens{};
    for (auto& token : tokens)
    {
        std::jthread origin{[&token]
                            {
                                token = detail::current_thread_identity();
                                EXPECT_EQ(token, detail::current_thread_identity());
                            }};
    }

    std::sort(tokens.begin(), tokens.end());
    EXPECT_GT(tokens.front(), 0U);
    EXPECT_EQ(std::adjacent_find(tokens.begin(), tokens.end()), tokens.end());
}

/// @brief Own a private scheduler and always drain it before prepared storage is released.
struct prepared_pool
{
    /// @brief Start one worker with ordinary admission for a controlled preparation check.
    prepared_pool()
    {
        job_system_options options;
        options.worker_count = 1;
        pool = std::make_shared<detail::scheduler>(options);
    }

    /// @brief Stop workers before destroying their synchronization state.
    ~prepared_pool()
    {
        pool->drain_and_stop();
    }

    std::shared_ptr<detail::scheduler> pool; ///< Runtime outlives source and prepared task storage.
};

/// @brief A single predecessor uses an inline owner instead of allocating vector storage.
TEST(task_storage_tests, one_prerequisite_does_not_allocate_dependency_vector_storage)
{
    prepared_pool owned;
    const auto source = owned.pool->submit_task("source",
                                                [](job_context&)
                                                {
                                                    return job_result::success();
                                                },
                                                {}, {}, {});
    EXPECT_TRUE(source.wait_result().has_value());
    detail::task_submission prepared;
    ASSERT_TRUE(owned.pool
                    ->prepare_task(prepared, "dependent",
                                   [](job_context&)
                                   {
                                       return job_result::success();
                                   },
                                   std::span{&source, 1}, {}, {})
                    .has_value());
    EXPECT_EQ(prepared.dependencies.capacity(), 0U);
    EXPECT_EQ(owned.pool->submitted, 1U);
}

/// @brief The inline path retains its source and rejects a foreign source without publication.
TEST(task_storage_tests, inline_prerequisite_keeps_ownership_and_validation)
{
    prepared_pool owned;
    prepared_pool foreign;
    auto source = owned.pool->submit_task("source",
                                          [](job_context&)
                                          {
                                              return job_result::success();
                                          },
                                          {}, {}, {});
    EXPECT_TRUE(source.wait_result().has_value());
    detail::task_submission prepared;
    ASSERT_TRUE(owned.pool
                    ->prepare_task(prepared, "next",
                                   [](job_context&)
                                   {
                                       return job_result::success();
                                   },
                                   std::span{&source, 1}, {}, {})
                    .has_value());
    EXPECT_EQ(prepared.prerequisites().size(), 1U);
    EXPECT_EQ(prepared.prerequisites().front()->name, "source");
    source = {};
    EXPECT_EQ(prepared.prerequisites().front()->status.load(), job_status::succeeded);
    auto wrong = foreign.pool->submit_task("foreign",
                                           [](job_context&)
                                           {
                                               return job_result::success();
                                           },
                                           {}, {}, {});
    detail::task_submission rejected;
    const auto failed = owned.pool->prepare_task(rejected, "invalid",
                                                 [](job_context&)
                                                 {
                                                     return job_result::success();
                                                 },
                                                 std::span{&wrong, 1}, {}, {});
    ASSERT_NE(failed.error_if(), nullptr);
    EXPECT_EQ(failed.error_if()->code, job_errc::invalid_handle);
    EXPECT_FALSE(rejected.task);
    EXPECT_EQ(owned.pool->submitted, 1U);
}
} // namespace atlas::jobs::tests
