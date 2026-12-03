/**
 * @file
 * @brief Repeated direct-task admission and dependency allocation measurements.
 */
#pragma once

#include <iosfwd>

namespace atlas::jobs::workloads
{
/// @brief Measure warmed repeated batches with retained results and competing producers.
void write_allocation_study(std::ostream& output);
} // namespace atlas::jobs::workloads
