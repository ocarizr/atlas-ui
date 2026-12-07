/**
 * @file
 * @brief Bounded steady-clock capture and owned RAII duration labels.
 */

#include "profiling_state.hpp"

#include <cmath>
#include <stdexcept>

namespace atlas::diagnostics
{
/// @brief Reject invalid configuration, handles or descriptors before mutating execution state.
void validate(const profiling_options& options)
{
    if (!options.max_events || !options.max_string_bytes || !options.process_id)
    {
        throw std::invalid_argument{"Profiling capacities and process ID must be positive"};
    }
}

/// @brief Validate capture limits and reserve event capacity only when capture is enabled.
profiler::impl::impl(profiling_options configuration) : options{configuration}
{
    validate(options);
    if (options.enabled)
    {
        events.reserve(options.max_events);
    }
}

/// @brief Create an empty bounded steady-clock event capture with explicit configuration.
profiler::profiler(profiling_options options) : impl_{std::make_unique<impl>(options)}
{
}

/// @brief Release profiler resources and complete its scoped cleanup.
profiler::~profiler() = default;

/// @brief Read immutable enablement before starting optional work at the producer.
bool profiler::enabled() const noexcept
{
    return impl_->options.enabled;
}

/// @brief Validate one borrowed profiling request and contain allocation/capture failures.
bool profiler::impl::record(std::string_view name, std::string_view category,
                            clock::time_point start, clock::time_point end, event_context context,
                            std::thread::id thread, detail::event_phase phase,
                            double value) noexcept
{
    if (!options.enabled)
    {
        return false;
    }

    const std::lock_guard lock{mutex};
    if (name.empty() || start < epoch || end < start || !std::isfinite(value) ||
        !detail::valid_utf8(name) || !detail::valid_utf8(category) ||
        !detail::valid_utf8(context.result) || !detail::valid_utf8(context.origin))
    {
        ++counts.errors;
        return false;
    }

    if ((phase == detail::event_phase::flow_begin || phase == detail::event_phase::flow_end) &&
        (!context.id || context.origin.empty()))
    {
        ++counts.errors;
        return false;
    }

    const auto remaining = options.max_string_bytes - counts.string_bytes;
    if (events.size() == options.max_events || name.size() > remaining ||
        category.size() > remaining - name.size() ||
        context.result.size() > remaining - name.size() - category.size() ||
        context.origin.size() > remaining - name.size() - category.size() - context.result.size())
    {
        ++counts.dropped;
        return false;
    }

    try
    {
        return append({name, category, start, end, context, thread, phase, value});
    }
    catch (...)
    {
        ++counts.errors;
        return false;
    }
}

/// @brief Copy a validated event into bounded owned capture storage under its mutex.
bool profiler::impl::append(const detail::capture_request& request)
{
    const auto& [name, category, start, end, context, thread, phase, value] = request;
    const auto identify = [&](auto& registry, const auto& identity) -> std::uint64_t
    {
        auto found = registry.find(identity);
        if (found != registry.end())
        {
            return found->second;
        }

        const auto count = threads.size() + devices.size();
        if (count == options.max_events)
        {
            return 0;
        }

        return registry.emplace(identity, count + 1).first->second;
    };
    const auto track =
        context.device_track ? identify(devices, context.device_track) : identify(threads, thread);
    if (!track)
    {
        ++counts.dropped;
        return false;
    }

    detail::captured_event event;
    event.name = name;
    event.category = category;
    event.result = context.result;
    event.origin = context.origin;
    event.phase = static_cast<char>(phase);
    event.timestamp = std::chrono::duration_cast<std::chrono::nanoseconds>(start - epoch).count();
    event.duration = std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count();
    event.thread = track;
    event.device_track = context.device_track;
    event.id = context.id;
    event.parent_id = context.parent_id;
    event.priority = context.priority;
    event.value = value;
    event.dependency_wait = context.dependency_wait;
    event.queue_wait = context.queue_wait;
    event.join = context.join;
    event.total = context.total;
    events.push_back(std::move(event));
    counts.string_bytes +=
        name.size() + category.size() + context.result.size() + context.origin.size();
    ++counts.recorded;
    return true;
}

/// @brief Record a validated steady-clock execution interval on the original execution thread.
bool profiler::duration(std::string_view name, std::string_view category, clock::time_point start,
                        clock::time_point end, event_context context,
                        std::thread::id thread) noexcept
{
    return impl_->record(name, category, start, end, context, thread, detail::event_phase::duration,
                         0);
}

/// @brief Record a point-in-time observation without implying an execution interval.
bool profiler::instant(std::string_view name, std::string_view category,
                       event_context context) noexcept
{
    if (!enabled())
    {
        return false;
    }

    const auto now = clock::now();
    return impl_->record(name, category, now, now, context, std::this_thread::get_id(),
                         detail::event_phase::instant, 0);
}

/// @brief Record a numeric event in the profiling timeline; this is not metric aggregation.
bool profiler::counter(std::string_view name, std::string_view category, double value) noexcept
{
    if (!enabled())
    {
        return false;
    }

    const auto now = clock::now();
    return impl_->record(name, category, now, now, {}, std::this_thread::get_id(),
                         detail::event_phase::counter, value);
}

/// @brief Explicit clock alignment keeps deferred device flows on the CPU epoch.
bool profiler::flow(std::string_view name, std::string_view category, clock::time_point at,
                    flow_phase phase, event_context context, std::thread::id thread) noexcept
{
    if (phase != flow_phase::begin && phase != flow_phase::end)
    {
        if (enabled())
        {
            const std::lock_guard lock{impl_->mutex};
            ++impl_->counts.errors;
        }

        return false;
    }

    return impl_->record(name, category, at, at, context, thread,
                         phase == flow_phase::begin ? detail::event_phase::flow_begin
                                                    : detail::event_phase::flow_end,
                         0);
}

/// @brief Return an observational snapshot of this instance's counters without resetting them.
profile_statistics profiler::statistics() const
{
    const std::lock_guard lock{impl_->mutex};
    return impl_->counts;
}

/// @brief Discard collected profiling events and reset capture accounting for a new capture window.
void profiler::clear()
{
    const std::lock_guard lock{impl_->mutex};
    impl_->events.clear();
    impl_->threads.clear();
    impl_->devices.clear();
    impl_->counts = {};
}

/// @brief Copy scope labels and capture start time while borrowing a profiler that must outlive the
/// scope.
profile_scope::profile_scope(profiler& capture, std::string_view name,
                             std::string_view category) noexcept
    : capture_{capture}
{
    if (!capture.enabled())
    {
        return;
    }

    start_ = profiler::clock::now();
    try
    {
        labels_.emplace(name, category);
    }
    catch (...)
    {
        (void)capture_.instant({}, {});
    }
}

/// @brief Record the elapsed interval only if owned scope-label initialization succeeded.
profile_scope::~profile_scope()
{
    if (labels_)
    {
        (void)capture_.duration(labels_->first, labels_->second, start_, profiler::clock::now());
    }
}
} // namespace atlas::diagnostics
