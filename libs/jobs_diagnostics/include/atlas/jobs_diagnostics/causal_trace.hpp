/**
 * @file
 * @brief Caller-owned combined causal export from bounded native scheduler snapshots.
 */
#pragma once
#include <cstdint>
#include <iosfwd>
#include <span>

namespace atlas::jobs
{
/// @brief Snapshot borrowed by the synchronous trace exporter.
struct job_trace_report;
} // namespace atlas::jobs

namespace atlas::jobs_diagnostics
{
/// @brief Borrow one immutable snapshot and assign application-owned batch/frame provenance.
struct causal_capture
{
    const jobs::job_trace_report& report; ///< Snapshot must outlive synchronous export.
    std::uint64_t batch_id{0};            ///< Optional caller correlation; zero means unspecified.
};

/// @brief Export body/queue/join intervals, dependencies, spawn and joins on a common timeline.
///
/// Runtime IDs distinguish task namespaces within one process. Each runtime may appear once;
/// snapshots from different processes need separate process IDs/documents. Pending/dropped counts
/// and missing endpoints remain explicit. Terminal snapshots do not show live callbacks, infer
/// hidden dependencies or reconstruct an exact critical path. No storage is opened by this adapter.
/// @param output Caller-owned stream, written after validation/serialization succeeds.
/// @param captures Bounded native snapshots, taken after idle for complete terminal graphs.
/// @param process_id Positive caller-assigned Chrome process identity.
void write_causal_trace(std::ostream& output, std::span<const causal_capture> captures,
                        std::uint32_t process_id = 1);
} // namespace atlas::jobs_diagnostics
