/**
 * @file
 * @brief Optional adaptation of terminal jobs into independent logging and profiling destinations.
 */

#include <atlas/diagnostics/logging.hpp>
#include <atlas/diagnostics/profiling.hpp>
#include <atlas/diagnostics/services.hpp>
#include <atlas/jobs/job_observer.hpp>
#include <atlas/jobs_diagnostics/observer.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <limits>
#include <new>

namespace atlas::jobs_diagnostics
{
namespace
{
/// @brief Map supported job outcomes to stable diagnostic strings.
std::string_view status_name(jobs::job_status status) noexcept
{
    switch (status)
    {
        case jobs::job_status::succeeded:
            return "succeeded";
        case jobs::job_status::failed:
            return "failed";
        case jobs::job_status::cancelled:
            return "cancelled";
        case jobs::job_status::skipped:
            return "skipped";
        default:
            return "unknown";
    }
}

/// @brief Report the bounded scheduler cause without rethrowing on the observer thread.
void log_completion(diagnostics::logger& log, const jobs::task_event& event) noexcept
{
    const auto result = status_name(event.status);
    const auto severity = event.status == jobs::job_status::failed ? diagnostics::log_level::error
                          : event.status == jobs::job_status::skipped
                              ? diagnostics::log_level::warning
                              : diagnostics::log_level::debug;
    if (!log.enabled(severity, "jobs"))
    {
        return;
    }

    // The fixed fields require at most four decimal uint64 values and 64 bytes of labels.
    // Preserve longer caller names without an unbounded allocation on every worker callback.
    constexpr std::size_t metadata = 160;
    std::array<char, 384> local;
    std::unique_ptr<char[]> storage;
    if (event.name.size() > local.size() - metadata)
    {
        if (event.name.size() <= std::numeric_limits<std::size_t>::max() - metadata)
        {
            storage.reset(new (std::nothrow) char[event.name.size() + metadata]);
        }

        if (!storage)
        {
            (void)log.write(diagnostics::log_level::error, "jobs",
                            "Job observation formatting failed");
            return;
        }
    }

    char* const start = storage ? storage.get() : local.data();
    char* const end = start + event.name.size() + metadata;
    auto* cursor = start;
    const auto text = [&](std::string_view field)
    {
        cursor = std::copy(field.begin(), field.end(), cursor);
    };
    const auto number = [&](std::uint64_t field)
    {
        cursor = std::to_chars(cursor, end, field).ptr;
    };
    text("job ");
    number(event.id);
    text(" ");
    text(event.name);
    text(" ");
    text(result);
    if (event.failure)
    {
        text(" code=");
        number(static_cast<unsigned>(event.failure->code));
        text(" origin=");
        number(event.failure->origin);
        text(" detail=");
        number(event.failure->detail);
    }

    (void)log.write(severity, "jobs", {start, static_cast<std::size_t>(cursor - start)});
}

/// @brief Optional adapter translating terminal direct-task metadata into independent
/// logging/capture destinations.
class observer final : public jobs::job_observer
{
  public:
    /// @brief Initialize optional adapter translating terminal direct-task metadata into
    /// independent logging/capture destinations.
    observer(std::shared_ptr<diagnostics::logger> log,
             std::shared_ptr<diagnostics::profiler> profile)
        : log_{std::move(log)}, profile_{std::move(profile)}
    {
    }

    /// @brief Observe terminal direct-task metadata; never wait on the scheduler or perform
    /// external I/O here.
    void completed(const jobs::task_event& event) noexcept override
    {
#if ATLAS_PROFILING_ENABLED
        if (profile_ && profile_->enabled())
        {
            const auto result = status_name(event.status);
            diagnostics::event_context context;
            context.id = event.id;
            context.parent_id = event.parent_id;
            context.result = result;
            context.priority = static_cast<std::uint32_t>(event.priority);
            context.dependency_wait = std::chrono::duration_cast<std::chrono::nanoseconds>(
                event.queued - event.submitted);
            context.queue_wait =
                std::chrono::duration_cast<std::chrono::nanoseconds>(event.started - event.queued);
            context.join = std::chrono::duration_cast<std::chrono::nanoseconds>(
                event.completed - event.body_finished);
            context.total = std::chrono::duration_cast<std::chrono::nanoseconds>(event.completed -
                                                                                 event.submitted);
            const auto category =
                event.category.empty() ? std::string_view{"jobs"} : event.category;
            // Suppressed bodies have dispatch/cleanup intervals, not executed CPU work.
            if (event.body_executed)
            {
                (void)profile_->duration(event.name, category, event.started, event.body_finished,
                                         context, event.execution_thread);
            }
            else
            {
                (void)profile_->duration(event.name, "jobs.suppressed", event.started,
                                         event.started, context, event.execution_thread);
            }

            (void)profile_->instant(event.name, "jobs.completion", context);
        }

#endif
        if (log_)
        {
            log_completion(*log_, event);
        }
    }

  private:
    /// @brief Optional retained structured logger used by the jobs adapter.
    std::shared_ptr<diagnostics::logger> log_;
    /// @brief Optional retained profiling destination used by the jobs adapter.
    std::shared_ptr<diagnostics::profiler> profile_;
};
} // namespace

/// @brief Compose optional logging/capture destinations; at least one destination must be present.
std::shared_ptr<jobs::job_observer> make_observer(std::shared_ptr<diagnostics::logger> log,
                                                  std::shared_ptr<diagnostics::profiler> profile)
{
    if (!log && !profile)
    {
        return {};
    }

    if (profile && !profile->enabled())
    {
        profile.reset();
        if (!log)
        {
            return {};
        }
    }

#if !ATLAS_PROFILING_ENABLED
    profile.reset();
    if (!log)
    {
        return {};
    }
#endif

    if (!profile && !log->enabled(diagnostics::log_level::debug, "jobs") &&
        !log->enabled(diagnostics::log_level::warning, "jobs") &&
        !log->enabled(diagnostics::log_level::error, "jobs"))
    {
        return {};
    }

    return std::make_shared<observer>(std::move(log), std::move(profile));
}
} // namespace atlas::jobs_diagnostics
