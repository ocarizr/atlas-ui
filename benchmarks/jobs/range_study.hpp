/** @file @brief Experimental range strategies; no production scheduling policy changes. */
#pragma once

#include <iosfwd>

namespace atlas::jobs::workloads
{
/// @brief Emit checked raw timing samples and separate allocation censuses from warmed pools.
void write_range_study(std::ostream& output, bool smoke);
} // namespace atlas::jobs::workloads
