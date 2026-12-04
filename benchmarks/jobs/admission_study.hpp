/**
 * @file
 * @brief Repeatable admission accounting cost and saturation allocation study.
 */

#pragma once

#include <iosfwd>

namespace atlas::jobs::workloads
{
/// @brief Emit concurrent producer latency, recovery and separate allocation censuses.
void write_admission_study(std::ostream& output);
} // namespace atlas::jobs::workloads
