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

/// @brief Validation or delivery outcome. Invalid input never reaches the caller stream.
enum class trace_status : std::uint8_t
{
    success,            ///< A complete trace was written.
    invalid_process,    ///< Process identity must be positive.
    invalid_runtime,    ///< Runtime identity is empty or duplicated.
    invalid_task,       ///< Task identity, timestamps or terminal status are inconsistent.
    invalid_label,      ///< Task names and categories must be valid UTF-8.
    invalid_dependency, ///< Dependency links must respect task readiness.
    invalid_parent,     ///< Child work must lie within its parent scope.
    output_failed       ///< Stream refused the document or requested exception delivery.
};

/// @brief Export body/queue/join intervals, dependencies, spawn and joins on a common timeline.
///
/// Runtime IDs distinguish task namespaces within one process. Each runtime may appear once;
/// snapshots from different processes need separate process IDs/documents. Pending/dropped counts
/// and missing endpoints remain explicit. Terminal snapshots do not show live callbacks, infer
/// hidden dependencies or reconstruct an exact critical path. No storage is opened by this adapter.
/// @param output Caller-owned stream with exceptions disabled, written after validation succeeds.
/// @param captures Bounded native snapshots, taken after idle for complete terminal graphs.
/// @param process_id Positive caller-assigned Chrome process identity.
[[nodiscard]] trace_status write_causal_trace(std::ostream& output,
                                              std::span<const causal_capture> captures,
                                              std::uint32_t process_id = 1);
} // namespace atlas::jobs_diagnostics
