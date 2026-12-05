/** @file @brief Direct-task, dependency-chain and registered-notification storage comparisons. */
#pragma once
#include <iosfwd>

namespace atlas::jobs::workloads
{
/// @brief Emit raw timing and separate allocation waves; smoke uses two samples instead of 100.
void write_task_storage_study(std::ostream& output, bool smoke);
} // namespace atlas::jobs::workloads
