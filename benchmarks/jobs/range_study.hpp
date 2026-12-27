/** @file @brief Experimental range strategies; no production scheduling policy changes. */
#pragma once

#include <iosfwd>

namespace atlas::jobs::workloads
{
/// @brief Write schema-v1 XML comparing six strategies on persistent workers and producers.
///
/// Each case warms every strategy, verifies each wave's output and collects allocation requests
/// separately from timing. A separate bounded runtime checks admission-record release.
/// @param output XML destination; stream failures follow its configured exception policy.
/// @param smoke Select 12 cases with two samples per strategy instead of 68 cases with 100 samples.
[[nodiscard]] bool write_range_study(std::ostream& output, bool smoke);
} // namespace atlas::jobs::workloads
