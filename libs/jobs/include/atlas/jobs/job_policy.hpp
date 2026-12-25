/**
 * @file
 * @brief Admission overload, weighted dispatch classes and cooperative cancellation policy.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <stop_token>

namespace atlas::jobs
{
/// @brief Explicit range assignment; neither mode executes on the submitting coordinator.
enum class range_execution : std::uint8_t
{
    /// @brief Schedule one child per chunk when the range exceeds the grain.
    chunks,
    /// @brief Execute bounded chunks in order inside one scheduled range task.
    single_task
};

/// @brief Caller-tuned range policy without online calibration or element-count heuristics.
struct range_policy
{
    /// @brief Positive maximum callback span size, preserved by every execution mode.
    std::size_t grain;
    /// @brief Legacy chunk fan-out by default; explicitly select single_task to avoid it.
    range_execution execution{range_execution::chunks};
};

/// @brief Weighted high/normal/background dispatch classes, not preemption or real-time deadlines.
enum class job_priority : std::uint8_t
{
    /// @brief Highest weighted service class; it does not preempt callbacks already running.
    high,
    /// @brief Default weighted service class used by ordinary and legacy work.
    normal,
    /// @brief Lowest weighted service class with progress while continuously ready.
    background
};

/// @brief Scheduling class and cooperative stop token inherited by attached child scopes.
struct job_options
{
    /// @brief Explicit weighted scheduling class inherited by attached children.
    job_priority priority{job_priority::normal};
    /// @brief Cooperative stop token; running bodies must explicitly check it.
    std::stop_token cancellation{};
};

} // namespace atlas::jobs
