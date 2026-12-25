/**
 * @file
 * @brief Behavioral coverage for job system fixture with isolated scenario ownership and cleanup.
 */

#pragma once

#include <atlas/jobs/job_system.hpp>
#include <gtest/gtest.h>

#include <atomic>
#include <future>
#include <mutex>

namespace atlas::jobs::tests
{
/// @brief Scenario state for signal gate, isolated per test and released through RAII.
class signal_gate
{
  public:
    /// @brief Release the controlled gate without relying on timing sleeps.
    void open() noexcept
    {
        opened_.store(true, std::memory_order_release);
        opened_.notify_all();
    }

    /// @brief Observe writes preceding the release, including when opening precedes waiting.
    void wait() const noexcept
    {
        opened_.wait(false, std::memory_order_acquire);
    }

  private:
    std::atomic<bool> opened_{false}; ///< The gate remains open throughout fixture teardown.
};

/// @brief Scenario state for job system fixture, isolated per test and released through RAII.
class job_system_fixture : public testing::Test
{
  protected:
    /// @brief Drain and join per-test work before releasing fixture-owned data.
    void TearDown() override
    {
        gate.open();
        system.shutdown();
    }

    /// @brief Scenario-owned system used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    job_system system{2};
    /// @brief Scenario-owned gate used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    signal_gate gate;
};
} // namespace atlas::jobs::tests
