/** @file @brief Persistent-producer instrumentation comparisons with separate allocation censuses.
 */
#pragma once
#include <iosfwd>

namespace atlas::jobs_diagnostics::benchmarks
{
/// @brief Emit verified XML observations, without imposing wall-time thresholds.
[[nodiscard]] bool overhead_study(std::ostream& output, bool smoke);
/// @brief Compare disabled/enabled duration producers using long labels and retained samples.
[[nodiscard]] bool scope_study(std::ostream& output, bool smoke);
/// @brief Isolate payload binding, task storage and prerequisite edges in untimed censuses.
bool allocation_paths(std::ostream& output);
/// @brief Export two independent known causal graphs for schema and optional native import checks.
bool causal_study(std::ostream& output);
/// @brief Export a representative four-producer range wave with exact output and complete joins.
bool workload_trace(std::ostream& output);
} // namespace atlas::jobs_diagnostics::benchmarks
