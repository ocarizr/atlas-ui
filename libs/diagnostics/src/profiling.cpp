/**
 * @file
 * @brief Bounded steady-clock capture and owned RAII duration labels.
 */

#include "profiling_state.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <new>

namespace atlas::diagnostics
{
/// @brief Reject invalid configuration, handles or descriptors before mutating execution state.
bool validate(const profiling_options& options) noexcept
{
    constexpr auto maximum = std::numeric_limits<std::ptrdiff_t>::max();
    return options.max_events && options.max_events <= maximum / sizeof(detail::captured_event) &&
           options.max_string_bytes &&
           options.max_string_bytes <= static_cast<std::size_t>(maximum) && options.process_id;
}

/// @brief Reserve both budgets once so producer admission requires no heap operations.
profiler::impl::impl(profiling_options configuration) : options{configuration}
{
    if (options.enabled)
    {
        events.reset(new (std::nothrow) detail::captured_event[options.max_events]);
        labels.reset(new (std::nothrow) char[options.max_string_bytes]);
    }
}

/// @brief Publish only a complete capture or an intentionally disabled instance.
profiler::profiler(profiling_options options)
    : impl_{validate(options) ? new(std::nothrow) impl{options} : nullptr}
{
    if (impl_ && options.enabled && (!impl_->events || !impl_->labels))
    {
        impl_.reset();
    }
}

/// @brief Distinguish an invalid configuration or failed reservation from disabled capture.
bool profiler::valid() const noexcept
{
    return impl_ != nullptr;
}

/// @brief Rebind the four event views into the previously checked byte range.
void detail::captured_event::copy_labels(char*& next) noexcept
{
    for (auto* label : {&name, &category, &result, &origin})
    {
        const auto* begin = next;
        next = std::copy(label->begin(), label->end(), next);
        *label = {begin, label->size()};
    }
}

/// @brief Release profiler resources and complete its scoped cleanup.
profiler::~profiler() = default;

/// @brief Read immutable enablement before starting optional work at the producer.
bool profiler::enabled() const noexcept
{
    return valid() && impl_->options.enabled;
}

/// @brief Validate one borrowed profiling request and contain allocation/capture failures.
bool profiler::impl::record(std::string_view name, std::string_view category,
                            clock::time_point start, clock::time_point end, event_context context,
                            std::thread::id thread, detail::event_phase phase,
                            double value) noexcept
{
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
    if (counts.recorded == options.max_events || name.size() > remaining ||
        category.size() > remaining - name.size() ||
        context.result.size() > remaining - name.size() - category.size() ||
        context.origin.size() > remaining - name.size() - category.size() - context.result.size())
    {
        ++counts.dropped;
        return false;
    }

    return append({name, category, start, end, context, thread, phase, value});
}

/// @brief Copy a validated event into bounded owned capture storage under its mutex.
bool profiler::impl::append(const detail::capture_request& request)
{
    const auto& [name, category, start, end, context, thread, phase, value] = request;
    detail::captured_event event;
    event.name = name;
    event.category = category;
    event.result = context.result;
    event.origin = context.origin;
    event.phase = static_cast<char>(phase);
    event.timestamp = std::chrono::duration_cast<std::chrono::nanoseconds>(start - epoch).count();
    event.duration = std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count();
    event.producer = thread;
    event.device_track = context.device_track;
    event.id = context.id;
    event.parent_id = context.parent_id;
    event.priority = context.priority;
    event.value = value;
    event.dependency_wait = context.dependency_wait;
    event.queue_wait = context.queue_wait;
    event.join = context.join;
    event.total = context.total;
    auto* next = labels.get() + counts.string_bytes;
    event.copy_labels(next);
    events[counts.recorded] = event;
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
    return enabled() && impl_->record(name, category, start, end, context, thread,
                                      detail::event_phase::duration, 0);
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

    return enabled() && impl_->record(name, category, at, at, context, thread,
                                      phase == flow_phase::begin ? detail::event_phase::flow_begin
                                                                 : detail::event_phase::flow_end,
                                      0);
}

/// @brief Return an observational snapshot of this instance's counters without resetting them.
profile_statistics profiler::statistics() const
{
    if (!valid())
    {
        return {0, 0, 1, 0};
    }

    const std::lock_guard lock{impl_->mutex};
    return impl_->counts;
}

/// @brief Discard collected profiling events and reset capture accounting for a new capture window.
void profiler::clear()
{
    if (!valid())
    {
        return;
    }

    const std::lock_guard lock{impl_->mutex};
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
    constexpr auto maximum = static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max());
    if (category.size() <= maximum && name.size() <= maximum - category.size())
    {
        labels_.reset(new (std::nothrow) char[name.size() + category.size()]);
    }

    if (!labels_)
    {
        (void)capture_.instant({}, {});
        return;
    }

    auto* second = std::copy(name.begin(), name.end(), labels_.get());
    std::copy(category.begin(), category.end(), second);
    name_ = {labels_.get(), name.size()};
    category_ = {second, category.size()};
}

/// @brief Record the elapsed interval only if owned scope-label initialization succeeded.
profile_scope::~profile_scope()
{
    if (labels_)
    {
        (void)capture_.duration(name_, category_, start_, profiler::clock::now());
    }
}
} // namespace atlas::diagnostics
