/**
 * @file
 * @brief Behavioral coverage for dispatch with isolated scenario ownership and cleanup.
 */

#include "job_system_fixture.hpp"

#include <atomic>
#include <vector>

namespace atlas::jobs::tests
{
/// @brief Capture-free callable used to verify direct-dispatch compile-time constraints.
constexpr auto stateless = [](job_context&, int&)
{
};
/// @brief Stateful closure used only to assert concept rejection; it is never dispatched.
constexpr auto captured = [value = 1](job_context&, int& data)
{
    data += value;
};
static_assert(job_function<decltype(stateless), int>);
static_assert(!job_function<decltype(captured), int>);

/// @brief Null roots reject before reserving scheduler capacity and retain the original reason.
TEST_F(job_system_fixture, missing_function_never_publishes_a_task)
{
    void (*missing)(job_context&) = nullptr;
    const auto rejected = system.dispatcher().run("invalid", missing);
    const auto outcome = rejected.outcome();
    ASSERT_NE(outcome.error_if(), nullptr);
    EXPECT_EQ(outcome.error_if()->code, job_errc::invalid_callback);
    const auto waited = rejected.wait_result();
    ASSERT_NE(waited.error_if(), nullptr);
    EXPECT_EQ(waited.error_if()->code, job_errc::invalid_callback);
    EXPECT_EQ(waited.error_if()->origin, 0U);
    EXPECT_EQ(system.statistics().submitted, 0U);
}

/// @brief Verify context only jobs do not require dummy payloads.
TEST_F(job_system_fixture, context_only_jobs_do_not_require_dummy_payloads)
{
    auto jobs = system.dispatcher();
    auto root = jobs.run("parent",
                         [](job_context& context)
                         {
                             context.spawn("child",
                                           [](job_context&)
                                           {
                                           });
                         });
    EXPECT_TRUE(jobs.after(root, "next",
                           [](job_context&)
                           {
                           })
                    .wait_result()
                    .has_value());
    EXPECT_EQ(system.statistics().completed, 3U);
}

/// @brief Verify direct handles sequence jobs without a graph.
TEST_F(job_system_fixture, direct_handles_sequence_jobs_without_a_graph)
{
    auto jobs = system.dispatcher();
    auto value = std::make_shared<int>(0);
    const auto first = jobs.run("produce", value,
                                [](job_context&, auto& data)
                                {
                                    *data = 21;
                                });
    const auto next = jobs.after(first, "transform", value,
                                 [](job_context&, auto& data)
                                 {
                                     *data *= 2;
                                 });
    EXPECT_TRUE(jobs.after(next, "consume", value,
                           [](job_context&, auto& data)
                           {
                               EXPECT_EQ(*data, 42);
                           })
                    .wait_result()
                    .has_value());
    EXPECT_EQ(next.status(), job_status::succeeded);
    EXPECT_EQ(next.name(), "transform");
    EXPECT_TRUE(next.failure_name().empty());
    EXPECT_TRUE(next.wait_result().has_value());
}

/// @brief Verify fan in and fences observe all results.
TEST_F(job_system_fixture, fan_in_and_fences_observe_all_results)
{
    auto jobs = system.dispatcher();
    auto total = std::make_shared<std::atomic<int>>(0);
    std::vector<task_handle> prerequisites;
    prerequisites.reserve(65);
    for (int index = 0; index < 64; ++index)
    {
        prerequisites.push_back(jobs.run("add", total,
                                         [](job_context&, auto& data)
                                         {
                                             ++*data;
                                         }));
    }

    prerequisites.push_back(prerequisites.front());
    EXPECT_TRUE(jobs.after(prerequisites, "join", total,
                           [](job_context&, auto& data)
                           {
                               EXPECT_EQ(data->load(), 64);
                           })
                    .wait_result()
                    .has_value());
    EXPECT_TRUE(jobs.fence("empty", {}).wait_result().has_value());
    EXPECT_EQ(system.statistics().submitted, 66U);
}

/// @brief Verify move only data is owned and the context is injected.
TEST_F(job_system_fixture, move_only_data_is_owned_and_the_context_is_injected)
{
    /// @brief Scenario state for input, isolated per test and released through RAII.
    struct input
    {
        /// @brief Scenario-owned value used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        std::unique_ptr<int> value;
        /// @brief Scenario-owned output used to observe behavior and cleanup without sharing
        /// mutable state between tests.
        std::shared_ptr<std::atomic<int>> output;
    };

    auto output = std::make_shared<std::atomic<int>>(0);
    EXPECT_TRUE(system.dispatcher()
                    .run("owned", input{std::make_unique<int>(42), output},
                         [](job_context&, input& data)
                         {
                             *data.output = *data.value;
                         })
                    .wait_result()
                    .has_value());
    EXPECT_EQ(output->load(), 42);
    // Async unique_ptr ownership escapes analyzer modeling; payload cleanup is tested separately.
} // NOLINT(clang-analyzer-cplusplus.NewDeleteLeaks)

/// @brief Verify invalid dependencies are rejected before submission.
TEST_F(job_system_fixture, invalid_dependencies_are_rejected_before_submission)
{
    auto jobs = system.dispatcher();
    job_system other{1};
    auto foreign = other.dispatcher().run("foreign", 0, stateless);
    const auto invalid = jobs.try_after(task_handle{}, "invalid", 0, stateless).admission();
    const auto wrong = jobs.try_after(foreign, "foreign", 0, stateless).admission();
    const auto empty = jobs.try_run("", 0, stateless).admission();
    ASSERT_NE(invalid.error_if(), nullptr);
    ASSERT_NE(wrong.error_if(), nullptr);
    ASSERT_NE(empty.error_if(), nullptr);
    EXPECT_EQ(invalid.error_if()->code, job_errc::invalid_handle);
    EXPECT_EQ(wrong.error_if()->code, job_errc::invalid_handle);
    EXPECT_EQ(empty.error_if()->code, job_errc::invalid_name);
    EXPECT_EQ(system.statistics().submitted, 0U);
}

/// @brief Verify failed prerequisites skip callbacks and preserve the original error.
TEST_F(job_system_fixture, failed_prerequisites_skip_callbacks_and_preserve_the_original_error)
{
    auto jobs = system.dispatcher();
    auto forbidden = std::make_shared<std::atomic<int>>(0);
    auto failed =
        jobs.run("failed", 0,
                 [](job_context&, int&) noexcept
                 {
                     return job_result::failure(job_failure{job_errc::callback_failed, 83});
                 });
    auto skipped = jobs.after(failed, "skipped", forbidden,
                              [](job_context&, auto& data)
                              {
                                  ++*data;
                              });
    EXPECT_FALSE(skipped.wait_result().has_value());
    EXPECT_EQ(skipped.status(), job_status::skipped);
    EXPECT_EQ(forbidden->load(), 0);
    const auto result = skipped.wait_result();
    ASSERT_NE(result.error_if(), nullptr);
    EXPECT_EQ(result.error_if()->origin, failed.id());
    EXPECT_EQ(result.error_if()->detail, 83U);
    EXPECT_EQ(skipped.failure_name(), "failed");
    EXPECT_TRUE(jobs.run("still alive", 0, stateless).wait_result().has_value());
}
} // namespace atlas::jobs::tests
