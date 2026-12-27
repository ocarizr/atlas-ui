/**
 * @file
 * @brief Behavioral coverage for task lifetime with isolated scenario ownership and cleanup.
 */

#include "job_system_fixture.hpp"

#include <atomic>

namespace atlas::jobs::tests
{
/// @brief Scenario state for cleanup probe, isolated per test and released through RAII.
struct cleanup_probe
{
    /// @brief Scenario-owned system used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    job_system* system;
    /// @brief Scenario-owned released used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    std::shared_ptr<std::atomic<int>> released;

    /// @brief Release cleanup probe resources and complete its scoped cleanup.
    ~cleanup_probe()
    {
        (void)system->statistics();
        ++*released;
    }
};

/// @brief Scenario state for replacement input, isolated per test and released through RAII.
struct replacement_input
{
    /// @brief Scenario-owned system used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    job_system* system;
    /// @brief Scenario-owned gate used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    signal_gate* gate;
    /// @brief Scenario-owned started used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    std::shared_ptr<std::promise<void>> started;
    /// @brief Scenario-owned published used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    std::shared_ptr<std::promise<void>> published;
    /// @brief Scenario-owned released used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    std::shared_ptr<std::atomic<int>> released;
};

/// @brief Admit child failures in deterministic registration order for propagation checks.
void spawn_ordered_failures(job_context& context, replacement_input& data)
{
    context.spawn("first child", data,
                  [](job_context&, replacement_input& child) noexcept
                  {
                      child.started->set_value();
                      child.gate->wait();
                      return job_result::failure(job_failure{job_errc::callback_failed, 1});
                  });
    auto probe = std::make_shared<cleanup_probe>(data.system, data.released);
    context.spawn("second child", std::move(probe),
                  [](job_context&, std::shared_ptr<cleanup_probe>&) noexcept
                  {
                      return job_result::failure(job_failure{job_errc::callback_failed, 2});
                  });
    data.published->set_value();
}

/// @brief Verify replacing an earlier child failure does not destroy job payloads under lock.
TEST_F(job_system_fixture, replacing_an_earlier_child_failure_does_not_destroy_payloads_under_lock)
{
    auto started = std::make_shared<std::promise<void>>();
    auto ready = started->get_future();
    auto published = std::make_shared<std::promise<void>>();
    auto children_published = published->get_future();
    auto released = std::make_shared<std::atomic<int>>(0);
    auto parent = system.dispatcher().run(
        "parent", replacement_input{&system, &gate, started, published, released},
        spawn_ordered_failures);
    EXPECT_EQ(ready.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    EXPECT_EQ(children_published.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    ASSERT_TRUE(system
                    .wait_result(system.submit(
                        []
                        {
                        }))
                    .has_value());
    gate.open();
    EXPECT_FALSE(parent.wait_result().has_value());
    EXPECT_EQ(parent.failure_name(), "first child");
    EXPECT_EQ(released->load(), 1);
}

/// @brief Verify discarded parent failures release job payloads outside pool locks.
TEST_F(job_system_fixture, discarded_parent_failures_release_payloads_outside_pool_locks)
{
    /// @brief The child's input retains the publisher's cleanup until the join completes.
    struct input
    {
        signal_gate* gate; ///< Host signal remains alive through shutdown.
        std::shared_ptr<std::promise<void>> started; ///< Child startup acknowledgment.
        std::shared_ptr<cleanup_probe> owner; ///< Destroyed after both scopes release the input.
    };

    auto started = std::make_shared<std::promise<void>>();
    auto ready = started->get_future();
    auto released = std::make_shared<std::atomic<int>>(0);
    auto parent = system.dispatcher().try_run(
        "parent", input{&gate, started, std::make_shared<cleanup_probe>(&system, released)},
        [](job_context& context, input& data) noexcept
        {
            const auto child = context.try_spawn("held child", data,
                                                 [](job_context&, input& held)
                                                 {
                                                     held.started->set_value();
                                                     held.gate->wait();
                                                 });
            if (!child.admission().has_value())
            {
                return child.admission();
            }

            return job_result::failure(job_failure{job_errc::callback_failed, 2});
        });
    EXPECT_EQ(ready.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    ASSERT_TRUE(system
                    .wait_result(system.submit(
                        []
                        {
                        }))
                    .has_value()); // The other worker has closed the parent body.
    EXPECT_EQ(parent.status(), job_status::joining);
    parent = {};
    gate.open();
    system.shutdown();
    EXPECT_EQ(released->load(), 1);
}
} // namespace atlas::jobs::tests
