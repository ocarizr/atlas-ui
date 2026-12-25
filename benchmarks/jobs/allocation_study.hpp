/**
 * @file
 * @brief Repeated direct-task admission and dependency allocation measurements.
 */
#pragma once

#include <iosfwd>

namespace atlas::jobs::workloads
{
/// @brief Emit schema-v1 short-task XML for eight fixed producer/worker/topology cases.
///
/// Each case warms one runtime, then measures seven timed batches and seven separate
/// process-wide allocation censuses. Batches retain 256 handles per producer through idle.
/// Empty task bodies test orchestration only; this mode has no checksum oracle or trace.
/// Use one census collector at a time; unrelated allocating work would contaminate counts.
/// @param output Destination for 56 samples with durations in nanoseconds and allocation totals
/// from separate batches. Stream failures follow the destination's exception policy.
[[nodiscard]] bool write_allocation_study(std::ostream& output);
} // namespace atlas::jobs::workloads
