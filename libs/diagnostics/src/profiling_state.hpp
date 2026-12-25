/**
 * @file
 * @brief Private owned event storage and validated borrowed capture requests.
 */

#pragma once

#include <atlas/diagnostics/profiling.hpp>

#include <mutex>

namespace atlas::diagnostics::detail
{
/// @brief Internal Chrome trace event phase used by validated capture requests.
enum class event_phase : char
{
    /// @brief Complete execution interval represented by a Chrome trace duration event.
    duration = 'X',
    /// @brief Point-in-time observation with no implied execution duration.
    instant = 'i',
    /// @brief Cumulative numeric aggregation or a profiling counter event in its enclosing enum.
    counter = 'C',
    flow_begin = 's', ///< Source of a namespaced causal edge.
    flow_end = 'f'    ///< Destination of a namespaced causal edge.
};

/// @brief Borrowed validated event input used only while appending one profiling observation.
struct capture_request
{
    /// @brief Borrowed name/category labels copied only when capture admission succeeds.
    std::string_view name, category;
    /// @brief Borrowed start/end timestamps delimiting the requested steady-clock interval.
    profiler::clock::time_point start, end;
    /// @brief Borrowed event correlation metadata copied only when event admission succeeds.
    event_context context;
    /// @brief Original measured execution thread, not necessarily the finishing observer thread.
    std::thread::id thread;
    /// @brief Internal Chrome event discriminator controlling required numeric fields.
    event_phase phase;
    /// @brief Finite numeric payload used by a profiling counter event.
    double value;
};

/// @brief Owned event payload and stable numeric attribution retained by a bounded capture.
struct captured_event
{
    /// @brief Label views refer to the containing capture or export snapshot.
    std::string_view name, category, result, origin;
    std::thread::id producer{}; ///< Resolved to a capture-local thread number during export.
    /// @brief Copy the labels to owned capture or snapshot storage and rebind all views.
    void copy_labels(char*& next) noexcept;
    /// @brief Chrome event phase or current synthetic-workload stage.
    char phase{'X'};
    /// @brief Relative timestamp and duration in nanoseconds from the capture's steady-clock
    /// origin.
    std::int64_t timestamp{0}, duration{0};
    /// @brief Thread/capture identity used for diagnostic attribution by this enclosing type.
    std::uint64_t thread{0}, id{0}, parent_id{0};
    /// @brief Device queue identity; independent of observed CPU thread identities.
    std::uint64_t device_track{0};
    /// @brief Optional numeric scheduling-class metadata copied into the event.
    std::uint32_t priority{0};
    /// @brief Current numeric observation or explicit scenario/workload value, according to its
    /// enclosing type.
    double value{0};
    /// @brief Time between submission and prerequisite eligibility.
    std::chrono::nanoseconds dependency_wait{}, queue_wait{}, join{}, total{};
};

/// @brief Validate complete UTF-8 sequences, rejecting truncation, overlong forms and invalid code
/// points.
bool valid_utf8(std::string_view text) noexcept;
/// @brief Escape a validated UTF-8 string for JSON without changing caller stream formatting.
void write_json_string(std::ostream& output, std::string_view value);
/// @brief Serialize one captured event with phase-specific fields and timing metadata.
bool write_event(std::ostream& output, std::uint32_t process, const captured_event& event,
                 std::uint64_t flow);
} // namespace atlas::diagnostics::detail

namespace atlas::diagnostics
{
/// @brief Private implementation state; callers interact through the enclosing public API.
struct profiler::impl
{
    /// @brief Copy a validated event into bounded owned capture storage under its mutex.
    bool append(const detail::capture_request& request);
    /// @brief Validate capture limits and reserve event capacity only when capture is enabled.
    explicit impl(profiling_options configuration);
    /// @brief Validate one borrowed profiling request and contain allocation/capture failures.
    bool record(std::string_view name, std::string_view category, clock::time_point start,
                clock::time_point end, event_context context, std::thread::id thread,
                detail::event_phase phase, double value) noexcept;
    /// @brief Explicit policy/configuration retained for this execution or subsystem.
    profiling_options options;
    /// @brief Steady-clock origin of this capture's exported relative timestamps.
    const clock::time_point epoch{clock::now()};
    /// @brief Synchronization for the enclosing shared registry/capture/execution state.
    mutable std::mutex mutex;
    /// @brief Fixed event and label arenas. Only the recorded prefix is visible to export.
    std::unique_ptr<detail::captured_event[]> events;
    std::unique_ptr<char[]> labels; ///< Backing bytes of the label views in the event array.
    /// @brief Retained profiling event, loss, error and string-byte accounting.
    profile_statistics counts;
};
} // namespace atlas::diagnostics
