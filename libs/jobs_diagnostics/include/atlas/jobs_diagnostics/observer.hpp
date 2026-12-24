/**
 * @file
 * @brief Optional adaptation of terminal jobs into independent logging and profiling destinations.
 */

#pragma once
#include <memory>

namespace atlas::diagnostics
{
/// @brief Optional structured log destination retained by the observer.
class logger;
/// @brief Optional timing destination retained by the observer.
class profiler;
} // namespace atlas::diagnostics

namespace atlas::jobs
{
/// @brief Scheduler callback interface implemented by the diagnostics adapter.
class job_observer;
} // namespace atlas::jobs

namespace atlas::jobs_diagnostics
{
/// At least one destination is required. Destinations outlive all accepted observations.
/// Returns null when immutable capture/logging policy makes all terminal delivery unnecessary.
std::shared_ptr<jobs::job_observer> make_observer(std::shared_ptr<diagnostics::logger> log,
                                                  std::shared_ptr<diagnostics::profiler> profile);
} // namespace atlas::jobs_diagnostics
