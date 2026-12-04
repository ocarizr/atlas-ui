/**
 * @file
 * @brief Bounded admission, retained results and atomic graph rejection.
 */

#include "job_system_fixture.hpp"

namespace atlas::jobs::tests
{
/// @brief Inspect accounting from destruction of a retained legacy exception.
struct release_probe
{
    job_system* system;      ///< Runtime kept alive through the legacy handle assignment.
    std::size_t observed{0}; ///< Reservation count during exception destruction.
    bool enabled{false};     ///< Ignore temporary exception copies during preparation.
};

/// @brief User exception cleanup must finish before its storage reservation returns.
struct observed_failure
{
    std::shared_ptr<release_probe> probe; ///< Shared observation with the coordinator.

    ~observed_failure()
    {
        if (probe->enabled)
        {
            probe->observed = probe->system->statistics().admission_records;
        }
    } ///< Observe final exception cleanup without throwing.
};

/// @brief Handle assignment keeps the old completion charged through user exception cleanup.
TEST(admission_tests, legacy_assignment_releases_exception_before_capacity)
{
    job_system_options options;
    options.max_admission_records = 1;
    job_system system{options};
    auto probe = std::make_shared<release_probe>();
    probe->system = &system;
    auto failure = std::make_exception_ptr(observed_failure{probe});
    auto retained = system.submit(
        [failure]
        {
            std::rethrow_exception(failure);
        });
    EXPECT_THROW(system.wait(retained), observed_failure);
    system.wait_idle();
    failure = {};
    probe->enabled = true;
    retained = {};
    EXPECT_EQ(probe->observed, 1U);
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
    system.wait(retained);
    EXPECT_THROW(system.submit_graph(graph), job_capacity_exceeded);
    retained = {};
    EXPECT_EQ(system.statistics().admission_records, 0U);
    EXPECT_NO_THROW(system.submit_graph(graph));
}

/// @brief Completed handles continue to charge retained result storage.
TEST(admission_tests, retained_result_rejects_then_releases_capacity)
{
    job_system_options options;
    options.max_admission_records = 1;
    job_system system{options};
    auto task = system.dispatcher().fence("retained", {});
    task.wait();
    EXPECT_THROW(system.dispatcher().fence("rejected", {}), job_capacity_exceeded);
    task = {};
    system.wait_idle();
    EXPECT_NO_THROW(system.dispatcher().fence("recovered", {}).wait());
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
    graph.precedes(first, second);
    EXPECT_THROW(system.submit_graph(graph), job_capacity_exceeded);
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
    EXPECT_THROW(system.dispatcher().fence("invalid", {task_handle{}}), std::invalid_argument);
    EXPECT_EQ(system.statistics().admission_records, 0U);
    job_graph graph;
    const auto node = graph.add("cycle",
                                []
                                {
                                });
    graph.precedes(node, node);
    EXPECT_THROW(system.submit_graph(graph), std::invalid_argument);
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
    graph.precedes(first, second);
    auto snapshot = system.submit_graph(graph);
    system.wait(legacy);
    system.wait(snapshot);
    system.wait_idle();
    EXPECT_EQ(system.statistics().admission_records, 4U);
    EXPECT_THROW(system.dispatcher().fence("full", {}), job_capacity_exceeded);
    snapshot = {};
    legacy = {};
    EXPECT_EQ(system.statistics().admission_records, 0U);
    EXPECT_NO_THROW(system.dispatcher().fence("recovered", {}).wait());
}

/// @brief Prerequisite arguments are conservatively charged even when duplicated or terminal.
TEST(admission_tests, duplicate_terminal_prerequisites_are_charged_before_preparation)
{
    job_system_options options;
    options.max_admission_records = 4;
    job_system system{options};
    auto source = system.dispatcher().fence("source", {});
    source.wait();
    auto dependent = system.dispatcher().fence("dependent", {source, source});
    dependent.wait();
    system.wait_idle();
    EXPECT_EQ(system.statistics().admission_records, 4U);
    EXPECT_THROW(system.dispatcher().fence("full", {}), job_capacity_exceeded);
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
