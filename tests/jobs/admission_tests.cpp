/**
 * @file
 * @brief Bounded admission, retained results and atomic graph rejection.
 */

#include "job_system_fixture.hpp"

namespace atlas::jobs::tests
{
/// @brief A failure is published only after retiring the captured input outside scheduler locks.
TEST(admission_tests, independent_cleanup_and_result_ownership_keep_capacity_charged)
{
    job_system_options options;
    options.max_admission_records = 1;
    signal_gate cleanup;
    std::promise<std::size_t> observed;
    auto ready = observed.get_future();
    job_system system{options};
    const auto coordinator = std::this_thread::get_id();
    auto probe = std::shared_ptr<int>(new int{1},
                                      [&](int* value)
                                      {
                                          delete value;
                                          observed.set_value(system.statistics().admission_records);
                                          if (std::this_thread::get_id() != coordinator)
                                          {
                                              cleanup.wait();
                                          }
                                      });
    auto retained = system.submit(
        [probe = std::move(probe)]() noexcept
        {
            return job_result::failure(
                job_failure{job_errc::callback_failed, static_cast<std::uint32_t>(*probe)});
        });
    const auto signal = ready.wait_for(std::chrono::seconds{3});
    const auto during = retained.outcome();
    cleanup.open();
    ASSERT_EQ(signal, std::future_status::ready);
    EXPECT_EQ(ready.get(), 1U);
    ASSERT_NE(during.error_if(), nullptr);
    EXPECT_EQ(during.error_if()->code, job_errc::not_ready);
    const auto waited = system.wait_result(retained);
    ASSERT_NE(waited.error_if(), nullptr);
    EXPECT_EQ(waited.error_if()->code, job_errc::callback_failed);
    auto copy = retained;
    retained = {};
    ASSERT_TRUE(system.try_wait_idle().has_value());
    EXPECT_EQ(system.statistics().admission_records, 1U);
    const auto repeated = copy.outcome();
    ASSERT_NE(repeated.error_if(), nullptr);
    EXPECT_EQ(repeated.error_if()->detail, 1U);
    copy = {};
    EXPECT_EQ(system.statistics().admission_records, 0U);
}

/// @brief Empty graphs still retain an aggregate result and cannot bypass the budget.
TEST(admission_tests, empty_graph_result_consumes_capacity)
{
    job_system_options options;
    options.max_admission_records = 1;
    job_system system{options};
    job_graph graph;
    auto retained = system.submit_graph(graph);
    EXPECT_TRUE(system.wait_result(retained).has_value());
    const auto rejected_graph = system.submit_graph(graph).admission();
    ASSERT_NE(rejected_graph.error_if(), nullptr);
    EXPECT_EQ(rejected_graph.error_if()->code, job_errc::capacity_exceeded);
    retained = {};
    EXPECT_EQ(system.statistics().admission_records, 0U);
    EXPECT_TRUE(system.submit_graph(graph).admission().has_value());
}

/// @brief Completed handles continue to charge retained result storage.
TEST(admission_tests, retained_result_rejects_then_releases_capacity)
{
    job_system_options options;
    options.max_admission_records = 1;
    job_system system{options};
    auto task = system.dispatcher().fence("retained", {});
    EXPECT_TRUE(task.wait_result().has_value());
    const auto rejected = system.dispatcher().try_fence("rejected", {}).admission();
    ASSERT_NE(rejected.error_if(), nullptr);
    EXPECT_EQ(rejected.error_if()->code, job_errc::capacity_exceeded);
    task = {};
    system.wait_idle();
    EXPECT_TRUE(system.dispatcher().try_fence("recovered", {}).wait_result().has_value());
}

/// @brief Reject an oversized graph before publishing any callback.
TEST(admission_tests, oversized_graph_has_no_side_effects)
{
    job_system_options options;
    options.max_admission_records = 2;
    job_system system{options};
    job_graph graph;
    std::atomic<int> calls{0};
    const auto first = graph.add("first",
                                 [&]
                                 {
                                     ++calls;
                                 });
    const auto second = graph.add("second",
                                  [&]
                                  {
                                      ++calls;
                                  });
    EXPECT_TRUE(graph.precedes(first, second).has_value());
    const auto rejected_graph = system.submit_graph(graph).admission();
    ASSERT_NE(rejected_graph.error_if(), nullptr);
    EXPECT_EQ(rejected_graph.error_if()->code, job_errc::capacity_exceeded);
    system.wait_idle();
    EXPECT_EQ(calls.load(), 0);
    EXPECT_EQ(system.statistics().submitted, 0U);
}

/// @brief Invalid preparation returns its entire reservation.
TEST(admission_tests, invalid_prerequisite_and_cycle_roll_back_reservations)
{
    job_system_options options;
    options.max_admission_records = 4;
    job_system system{options};
    const auto invalid = system.dispatcher().try_fence("invalid", {task_handle{}}).admission();
    ASSERT_NE(invalid.error_if(), nullptr);
    EXPECT_EQ(invalid.error_if()->code, job_errc::invalid_handle);
    EXPECT_EQ(system.statistics().admission_records, 0U);
    job_graph graph;
    const auto node = graph.add("cycle",
                                []
                                {
                                });
    EXPECT_TRUE(graph.precedes(node, node).has_value());
    const auto rejected_graph = system.submit_graph(graph).admission();
    ASSERT_NE(rejected_graph.error_if(), nullptr);
    EXPECT_EQ(rejected_graph.error_if()->code, job_errc::dependency_cycle);
    EXPECT_EQ(system.statistics().admission_records, 0U);
    EXPECT_EQ(system.statistics().submitted, 0U);
}

/// @brief Legacy completions and direct tasks share the same retained record budget.
TEST(admission_tests, legacy_handle_and_graph_snapshot_remain_charged)
{
    job_system_options options;
    options.max_admission_records = 4;
    job_system system{options};
    auto legacy = system.submit(
        []
        {
        });
    job_graph graph;
    const auto first = graph.add("first",
                                 []
                                 {
                                 });
    const auto second = graph.add("second",
                                  []
                                  {
                                  });
    EXPECT_TRUE(graph.precedes(first, second).has_value());
    auto snapshot = system.submit_graph(graph);
    ASSERT_TRUE(system.wait_result(legacy).has_value());
    EXPECT_TRUE(system.wait_result(snapshot).has_value());
    system.wait_idle();
    EXPECT_EQ(system.statistics().admission_records, 4U);
    const auto full = system.dispatcher().try_fence("full", {}).admission();
    ASSERT_NE(full.error_if(), nullptr);
    EXPECT_EQ(full.error_if()->code, job_errc::capacity_exceeded);
    snapshot = {};
    legacy = {};
    EXPECT_EQ(system.statistics().admission_records, 0U);
    EXPECT_TRUE(system.dispatcher().try_fence("recovered", {}).wait_result().has_value());
}

/// @brief Prerequisite arguments are conservatively charged even when duplicated or terminal.
TEST(admission_tests, duplicate_terminal_prerequisites_are_charged_before_preparation)
{
    job_system_options options;
    options.max_admission_records = 4;
    job_system system{options};
    auto source = system.dispatcher().fence("source", {});
    EXPECT_TRUE(source.wait_result().has_value());
    auto dependent = system.dispatcher().fence("dependent", {source, source});
    EXPECT_TRUE(dependent.wait_result().has_value());
    system.wait_idle();
    EXPECT_EQ(system.statistics().admission_records, 4U);
    const auto full = system.dispatcher().try_fence("full", {}).admission();
    ASSERT_NE(full.error_if(), nullptr);
    EXPECT_EQ(full.error_if()->code, job_errc::capacity_exceeded);
    dependent = {};
    EXPECT_EQ(system.statistics().admission_records, 1U);
}

/// @brief Results release safely after the runtime and its workers are destroyed.
TEST(admission_tests, retained_result_outlives_runtime)
{
    task_handle retained;
    {
        job_system_options options;
        options.max_admission_records = 1;
        job_system system{options};
        retained = system.dispatcher().fence("retained", {});
        system.shutdown();
    }
    EXPECT_EQ(retained.status(), job_status::succeeded);
    retained = {};
}
} // namespace atlas::jobs::tests
