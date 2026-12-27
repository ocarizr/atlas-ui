/** @file @brief Chrome causal flows from immutable native captures, outside scheduler hot paths. */
#include "causal_json.hpp"
#include <algorithm>
#include <atlas/jobs/job_trace.hpp>
#include <atlas/jobs_diagnostics/causal_trace.hpp>
#include <locale>
#include <map>
#include <sstream>

namespace atlas::jobs_diagnostics
{
namespace
{
using detail::quoted; ///< Adapter-local validated JSON string serialization.

/// @brief Named borrowed fields for one synchronous Chrome event observation.
struct event_description
{
    std::string_view name, category;         ///< Event labels copied during serialization.
    char phase;                              ///< Chrome phase character.
    std::chrono::nanoseconds time, duration; ///< Relative position and extent.
    std::string_view track;                  ///< Logical task or execution track.
    std::uint64_t flow{0}; ///< Document-local numeric edge identity, accepted by Chrome importers.
};

/// @brief Serialize a complete document locally so invalid snapshots cannot publish partial JSON.
class writer
{
  public:
    /// @brief Bind export identity and shared steady-clock origin.
    writer(std::uint32_t process, std::chrono::steady_clock::time_point origin)
        : process_{process}, origin_{origin}
    {
        output.imbue(std::locale::classic());
        output << "{\"traceEvents\":[";
    }

    /// @brief Emit one exact timestamped event; logical waits use task tracks, bodies worker
    /// tracks.
    void event(const causal_capture& capture, const jobs::task_trace& task,
               const event_description& description)
    {
        const auto& [name, category, phase, time, duration, track, flow] = description;
        if (!first_)
        {
            output << ',';
        }

        first_ = false;
        output << "{\"name\":";
        quoted(output, name);
        output << ",\"cat\":";
        quoted(output, category);
        output << ",\"ph\":\"" << phase << "\",\"pid\":" << process_ << ",\"tid\":";
        quoted(output, track);
        const auto absolute = capture.report.epoch + time - origin_;
        output << ",\"ts\":";
        detail::microseconds(
            output, std::chrono::duration_cast<std::chrono::nanoseconds>(absolute).count());
        if (phase == 'X')
        {
            output << ",\"dur\":";
            detail::microseconds(output, duration.count());
        }
        else if (phase == 'i')
        {
            output << ",\"s\":\"t\"";
        }
        else
        {
            output << ",\"id\":" << flow;
            if (phase == 'f')
            {
                output << ",\"bp\":\"e\"";
            }
        }

        output << ",\"args\":{\"runtime_id\":" << capture.report.runtime_id
               << ",\"batch_id\":" << capture.batch_id << ",\"task_id\":" << task.id
               << ",\"parent_id\":" << task.parent_id
               << ",\"status\":" << static_cast<unsigned>(task.status)
               << ",\"priority\":" << static_cast<unsigned>(task.priority)
               << ",\"dispatch_index\":" << task.dispatch_index << ",\"task_category\":";
        quoted(output, task.category);
        output << "}}";
    }

    /// @brief Pair both flow endpoints with a unique runtime/batch/edge identity.
    void edge(const causal_capture& capture, std::string_view kind, const jobs::task_trace& source,
              std::chrono::nanoseconds begin, const jobs::task_trace& target,
              std::chrono::nanoseconds end)
    {
        const auto id = next_flow_++;
        event(capture, source,
              {source.name, "jobs.causal.endpoint", 'i', begin, {}, track(capture, source), {}});
        event(capture, source, {kind, kind, 's', begin, {}, track(capture, source), id});
        event(capture, target,
              {target.name, "jobs.causal.endpoint", 'i', end, {}, track(capture, target), {}});
        event(capture, target, {kind, kind, 'f', end, {}, track(capture, target), id});
    }

    /// @brief Stable logical task tracks avoid implying that waiting consumes worker CPU time.
    static std::string track(const causal_capture& capture, const jobs::task_trace& task)
    {
        return "runtime/" + std::to_string(capture.report.runtime_id) + "/task/" +
               std::to_string(task.id);
    }

    std::ostringstream output; ///< Local document, copied to caller storage only after success.

  private:
    std::uint32_t process_; ///< Explicit process identity shared by the snapshots.
    std::chrono::steady_clock::time_point origin_; ///< Earliest runtime epoch.
    bool first_{true};           ///< JSON comma state across all runtime event sequences.
    std::uint64_t next_flow_{1}; ///< Unique numeric edge identities across combined captures.
};

/// @brief Index captured endpoints and export only real causal edges whose endpoints are present.
trace_status append(writer& out, const causal_capture& capture, std::size_t& missing)
{
    std::map<std::uint64_t, const jobs::task_trace*> tasks;
    for (const auto& task : capture.report.tasks)
    {
        if (!detail::valid_utf8(task.name) || !detail::valid_utf8(task.category))
        {
            return trace_status::invalid_label;
        }

        if (!task.id || !tasks.emplace(task.id, &task).second || task.submitted.count() < 0 ||
            task.submitted > task.queued || task.queued > task.started ||
            task.started > task.body_finished || task.body_finished > task.completed ||
            (task.status != jobs::job_status::succeeded &&
             task.status != jobs::job_status::failed && task.status != jobs::job_status::skipped &&
             task.status != jobs::job_status::cancelled))
        {
            return trace_status::invalid_task;
        }
    }

    for (const auto& task : capture.report.tasks)
    {
        const auto logical = writer::track(capture, task);
        // Logical waits are not worker occupancy and may overlap deliberately.
        const auto worker = "runtime/" + std::to_string(capture.report.runtime_id) +
                            (task.caller_thread ? "/caller/task/" + std::to_string(task.id)
                                                : "/worker/" + std::to_string(task.worker_index));
        out.event(capture, task, {task.name, "jobs.dispatch", 'i', task.started, {}, logical, {}});
        out.event(
            capture, task,
            {task.name, "jobs.queue", 'X', task.queued, task.started - task.queued, logical, {}});
        out.event(
            capture, task,
            {task.name,
             task.body_executed ? "jobs.body" : "jobs.suppressed",
             'X',
             task.started,
             task.body_executed ? task.body_finished - task.started : std::chrono::nanoseconds{},
             worker,
             {}});
        out.event(capture, task,
                  {task.name,
                   "jobs.join.wait",
                   'X',
                   task.body_finished,
                   task.completed - task.body_finished,
                   logical,
                   {}});
        out.event(capture, task,
                  {task.name, "jobs.completion", 'i', task.completed, {}, logical, {}});
        for (const auto prerequisite : task.prerequisites)
        {
            if (const auto found = tasks.find(prerequisite); found != tasks.end())
            {
                if (prerequisite == task.id || found->second->completed > task.queued)
                {
                    return trace_status::invalid_dependency;
                }

                out.edge(capture, "jobs.dependency", *found->second, found->second->completed, task,
                         task.started);
            }
            else
            {
                ++missing;
            }
        }

        if (task.parent_id)
        {
            if (const auto parent = tasks.find(task.parent_id); parent != tasks.end())
            {
                if (parent->second->started > task.submitted ||
                    task.submitted > parent->second->body_finished ||
                    task.completed > parent->second->completed)
                {
                    return trace_status::invalid_parent;
                }

                out.edge(capture, "jobs.spawn", *parent->second, task.submitted, task,
                         task.started);
                out.edge(capture, "jobs.join", task, task.completed, *parent->second,
                         parent->second->completed);
            }
            else
            {
                missing += 2;
            }
        }
    }

    return trace_status::success;
}
} // namespace

/// @brief Validate distinct runtimes, align epochs and preserve loss evidence beside causal flows.
trace_status write_causal_trace(std::ostream& output, std::span<const causal_capture> captures,
                                std::uint32_t process_id)
{
    if (!process_id)
    {
        return trace_status::invalid_process;
    }

    auto epoch = std::chrono::steady_clock::time_point::max();
    std::map<std::uint64_t, bool> identities;
    for (const auto& capture : captures)
    {
        if (!capture.report.runtime_id ||
            !identities.emplace(capture.report.runtime_id, true).second)
        {
            return trace_status::invalid_runtime;
        }

        epoch = std::min(epoch, capture.report.epoch);
    }

    writer document{process_id, epoch};
    std::size_t missing = 0;
    for (const auto& capture : captures)
    {
        const auto status = append(document, capture, missing);
        if (status != trace_status::success)
        {
            return status;
        }
    }

    document.output
        << "],\"displayTimeUnit\":\"ms\",\"metadata\":{\"schema_version\":1,\"missing_edges\":"
        << missing << ",\"captures\":[";
    bool first = true;
    for (const auto& capture : captures)
    {
        if (!first)
        {
            document.output << ',';
        }

        first = false;
        document.output << "{\"runtime_id\":" << capture.report.runtime_id
                        << ",\"batch_id\":" << capture.batch_id
                        << ",\"enabled\":" << (capture.report.enabled ? "true" : "false")
                        << ",\"pending\":" << capture.report.pending
                        << ",\"dropped\":" << capture.report.dropped << '}';
    }

    document.output << "]}}";
    if (!document.output || output.exceptions() != std::ios::goodbit)
    {
        return trace_status::output_failed;
    }

    output << document.output.view();
    return output ? trace_status::success : trace_status::output_failed;
}
} // namespace atlas::jobs_diagnostics
