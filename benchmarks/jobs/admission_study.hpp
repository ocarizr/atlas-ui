/**
 * @file
 * @brief Repeatable admission accounting cost and saturation allocation study.
 */

#pragma once

#include <iosfwd>

namespace atlas::jobs::workloads
{
/// @brief Run the admission matrix once for smoke checks or seven times for measurements.
[[nodiscard]] bool write_admission_study(std::ostream& output, bool smoke);
} // namespace atlas::jobs::workloads
