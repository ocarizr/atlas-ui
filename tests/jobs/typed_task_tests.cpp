/** @file @brief Typed task results across publication, joins and origin-thread delivery. */
#include "job_system_fixture.hpp"
#include <array>
#include <optional>
#include <random>
#include <thread>

namespace atlas::jobs::tests
{
namespace
{
/// @brief Distinct error payloads identify the selected callback even after multiple joins.
job_result fail(job_context&, std::uint32_t& code) noexcept
{
    return job_result::failure(job_failure{job_errc::callback_failed, code});
}

/// @brief Cooperative cancellation is a result even without a stop token.
job_result cancel(job_context&) noexcept
{
    return job_result::failure(job_failure{job_errc::cancelled});
}

static_assert(context_function<decltype(&cancel)>);
static_assert(job_function<decltype(&fail), std::uint32_t>);
static_assert(!context_function<job_result (*)(job_context&)>);
static_assert(!job_function<job_result (*)(job_context&, int&), int>);
static_assert(!job_function<decltype(&fail), std::string>);
static_assert(!detail::completion_function<job_result (*)(job_context&, const task_handle&)>);
static_assert(!detail::completion_data_function<
              int (*)(job_context&, const task_handle&, int&) noexcept, int>);

/// @brief Inspect an immutable error without borrowing storage from a temporary result.
void expect_failure(const job_result& result, job_failure expected)
{
    ASSERT_NE(result.error_if(), nullptr);
    EXPECT_EQ(result.error_if()->code, expected.code);
    EXPECT_EQ(result.error_if()->origin, expected.origin);
    EXPECT_EQ(result.error_if()->detail, expected.detail);
}
} // namespace

/// @brief Pending observation does not wait or consume a subsequently published result.
TEST_F(job_system_fixture, typed_poll_distinguishes_empty_pending_and_success)
{
    expect_failure(task_handle{}.outcome(), {job_errc::invalid_handle});
    expect_failure(task_handle{}.wait_result(), {job_errc::invalid_handle});
    const auto jobs = system.dispatcher();
    const auto prerequisite = jobs.run("gate", &gate,
                                       [](job_context&, signal_gate*& held)
                                       {
                                           held->wait();
                                       });
    const auto task = jobs.after(prerequisite, "pending",
                                 [](job_context&) noexcept
                                 {
                                     return job_result::success();
                                 });
    expect_failure(task.outcome(), {job_errc::not_ready});
    gate.open();
    EXPECT_TRUE(task.wait_result().has_value());
    EXPECT_TRUE(task.outcome().has_value());
    EXPECT_TRUE(task.failure_name().empty());
}

/// @brief A late notification can inspect a failed source and fail independently.
TEST_F(job_system_fixture, late_typed_notification_preserves_source_and_restores_coordinator)
{
    const auto jobs = system.dispatcher();
    const auto source = jobs.run("failed", 17U, &fail);
    expect_failure(source.wait_result(), {job_errc::callback_failed, 17, source.id()});
    const auto listener = jobs.callbacks().on_failure(
        source, "listener", std::make_unique<int>(1),
        [](job_context&, const task_handle& completed, std::unique_ptr<int>& step) noexcept
        {
            const auto result = completed.outcome();
            if (result.has_value())
            {
                return job_result::success();
            }

            auto error = *result.error_if();
            error.detail += static_cast<std::uint32_t>(*step);
            return job_result::failure(error);
        });
    const auto filtered = jobs.callbacks().on_success(
        source, "filtered",
        [](job_context&, const task_handle&) noexcept
        {
            return job_result::failure(job_failure{job_errc::delivery_failed});
        });
    EXPECT_FALSE(listener.ready());
    expect_failure(listener.wait_result(), {job_errc::callback_failed, 18, listener.id()});
    EXPECT_TRUE(filtered.wait_result().has_value());
    EXPECT_EQ(listener.failure_name(), "listener");
    EXPECT_EQ(source.failure_name(), "failed");
    expect_failure(source.outcome(), {job_errc::callback_failed, 17, source.id()});
}

/// @brief Delivery can release the last public handle while the coordinator is waiting on it.
TEST_F(job_system_fixture, typed_wait_retains_state_when_callback_resets_its_handle)
{
    const auto jobs = system.dispatcher();
    const auto source = jobs.fence("ready", {});
    task_handle pending;
    pending = jobs.callbacks().on_complete(
        source, "reset", &pending,
        [](job_context&, const task_handle&, task_handle*& handle) noexcept
        {
            *handle = {};
            return job_result::failure(job_failure{job_errc::callback_failed, 53});
        });
    const auto id = pending.id();
    expect_failure(pending.wait_result(), {job_errc::callback_failed, 53, id});
    expect_failure(pending.outcome(), {job_errc::invalid_handle});
}

/// @brief A range that fits in one grain reports the direct callback result without children.
TEST(typed_task_tests, one_grain_retains_its_own_identity)
{
    std::array<int, 2> values{};
    job_system pool{1};
    const auto range = pool.dispatcher().parallel_for(
        "single grain", std::span<int>{values}, 2,
        [](job_context&, std::span<int>&) noexcept
        {
            return job_result::failure(job_failure{job_errc::callback_failed, 9});
        });
    expect_failure(range.wait_result(), {job_errc::callback_failed, 9, range.id()});
    EXPECT_EQ(pool.statistics().completed, 1U);
}

/// @brief One worker exercises serial publication and four workers allow concurrent joins.
class typed_join_tests : public testing::TestWithParam<std::size_t>
{
};

/// @brief A coordinator-owned prerequisite completes last even when there is just one worker.
TEST_P(typed_join_tests, declared_order_survives_reversed_arrival_and_late_fan_in)
{
    job_system pool{GetParam()};
    const auto jobs = pool.dispatcher();
    const auto ready = jobs.fence("ready", {});
    EXPECT_TRUE(ready.wait_result().has_value());
    const auto first = jobs.callbacks().on_complete(
        ready, "first",
        [](job_context&, const task_handle&) noexcept
        {
            return job_result::failure(job_failure{job_errc::callback_failed, 11});
        });
    const auto second = jobs.run("second", 22U, &fail);
    const auto cancelled = jobs.run("cancelled", &cancel);
    const auto joined = jobs.after({cancelled, first, second}, "must skip",
                                   [](job_context&)
                                   {
                                       FAIL();
                                   });
    // Wait on another coordinator so that the first callback cannot be pumped yet.
    std::jthread other{[&]
                       {
                           expect_failure(second.wait_result(),
                                          {job_errc::callback_failed, 22, second.id()});
                       }};
    other.join();
    EXPECT_FALSE(first.ready());
    EXPECT_FALSE(joined.ready());
    expect_failure(joined.wait_result(), {job_errc::callback_failed, 11, first.id()});
    EXPECT_EQ(joined.status(), job_status::skipped);
    EXPECT_EQ(cancelled.status(), job_status::cancelled);
    expect_failure(cancelled.outcome(), {job_errc::cancelled, 0, cancelled.id()});
    const auto late = jobs.fence("late", {joined, second});
    expect_failure(late.wait_result(), {job_errc::callback_failed, 11, first.id()});
    EXPECT_EQ(late.failure_name(), "first");
}

/// @brief A cancelled parent must join all children and publish the earliest real child failure.
TEST_P(typed_join_tests, shutdown_joins_typed_children_before_returning_capacity)
{
    std::uint64_t first_id = 0;
    job_system_options options;
    options.worker_count = GetParam();
    options.max_admission_records = 7;
    job_system pool{options};
    auto parent = pool.dispatcher().run("parent", &first_id,
                                        [](job_context& context, std::uint64_t*& id) noexcept
                                        {
                                            context.spawn("cancelled", &cancel);
                                            *id = context.spawn("first", 7U, &fail).id();
                                            context.spawn("second", 8U, &fail);
                                            return cancel(context);
                                        });
    pool.shutdown();
    EXPECT_EQ(parent.status(), job_status::failed);
    expect_failure(parent.outcome(), {job_errc::callback_failed, 7, first_id});
    EXPECT_EQ(pool.statistics().completed, 4U);
    EXPECT_EQ(parent.failure_name(), "first");
    parent = {};
    EXPECT_EQ(pool.statistics().admission_records, 0U);
}

/// @brief Seeded inputs distinguish every chunk, independent of completion order.
TEST_P(typed_join_tests, typed_ranges_join_all_chunks_or_stop_at_first_serial_failure)
{
    std::array<std::uint32_t, 17> values{};
    job_system pool{GetParam()};
    for (const auto seed : {19U, 71U})
    {
        for (const auto mode : {range_execution::chunks, range_execution::single_task})
        {
            std::mt19937 random{seed};
            for (auto& value : values)
            {
                value = static_cast<std::uint32_t>(random()) | 1U;
            }

            const auto first = values.front();
            const auto root = pool.dispatcher().parallel_for(
                "range", std::span<std::uint32_t>{values}, {1, mode},
                [](job_context&, std::span<std::uint32_t>& chunk) noexcept
                {
                    return job_result::failure(
                        job_failure{job_errc::callback_failed, std::exchange(chunk.front(), 0U)});
                });
            const auto result = root.wait_result();
            ASSERT_NE(result.error_if(), nullptr);
            EXPECT_EQ(result.error_if()->detail, first);
            EXPECT_EQ(result.error_if()->code, job_errc::callback_failed);
            EXPECT_EQ(result.error_if()->origin == root.id(), mode == range_execution::single_task);
            EXPECT_EQ(root.failure_name(), mode == range_execution::chunks ? "range [0]" : "range");
            EXPECT_EQ(std::count(values.begin(), values.end(), 0U),
                      mode == range_execution::chunks ? 17 : 1);
            EXPECT_EQ(values.front(), 0U);
        }
    }
}

INSTANTIATE_TEST_SUITE_P(workers, typed_join_tests, testing::Values(1U, 4U));

#if ATLAS_JOBS_SANITIZER
/// @brief A guard retained beyond the body outranks a returned cancellation.
TEST(typed_task_tests, escaped_guard_overrides_explicit_cancellation)
{
    /// @brief Both the declaration and borrowed storage remain alive through callback exit.
    struct input
    {
        int value{};                         ///< Guarded storage retained until task retirement.
        std::optional<access_guard> escaped; ///< Deliberately kept after callback return.
    } data;

    job_system pool{1};
    const auto task = pool.dispatcher().run(
        "guard", &data,
        [](job_context& context, input*& payload) noexcept
        {
            auto guard = context.try_access(write_access(std::span{&payload->value, 1}));
            if (const auto* error = guard.error_if())
            {
                return job_result::failure(*error);
            }

            payload->escaped.emplace(std::move(*guard.value_if()));
            return cancel(context);
        });
    expect_failure(task.wait_result(), {job_errc::ownership_violation, 0, task.id()});
    EXPECT_EQ(task.status(), job_status::failed);
    data.escaped.reset();
}
#endif
} // namespace atlas::jobs::tests
