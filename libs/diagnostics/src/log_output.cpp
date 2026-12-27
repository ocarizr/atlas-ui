/** @file @brief Serialized injected outputs and checked storage rotation. */
#include "logging_state.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <limits>
#include <new>
#include <thread>

namespace atlas::diagnostics
{
/// @brief Nonrotating destinations explicitly refuse archive requests.
bool log_output::rotate(std::size_t) noexcept
{
    return false;
}

namespace
{
/// @brief Space for the formatted timestamp, producer, severity and delimiters.
constexpr std::size_t prefix_capacity = 128;

/// @brief Prevent recursive output from corrupting the current record or deadlocking admission.
struct output_scope
{
    /// @brief Record the current backend while permitting cleanup of independent workers.
    explicit output_scope(const void* owner) noexcept : backend{owner}, previous{current}
    {
        current = this;
    }

    /// @brief Restore the prior callback when nested cleanup returns.
    ~output_scope()
    {
        current = previous;
    }

    const void* backend;          ///< Opaque owner identity, never dereferenced.
    const output_scope* previous; ///< Prior synchronous callback on this thread.
    inline static thread_local const output_scope* current{}; ///< Innermost active callback.
};
} // namespace

/// @brief Nested cleanup cannot reenter any output already on the call stack.
bool detail::inside_output(const void* backend) noexcept
{
    for (auto* scope = output_scope::current; scope; scope = scope->previous)
    {
        if (!backend || scope->backend == backend)
        {
            return true;
        }
    }

    return false;
}

/// @brief Store the structured fields as slices of one allocation, preserving embedded nulls.
bool detail::message::assign(log_level level, std::string_view category,
                             std::string_view text) noexcept
{
    const auto now = std::chrono::system_clock::now();
    const auto producer = std::hash<std::thread::id>{}(std::this_thread::get_id());
    constexpr std::string_view ending = "\n";
    const auto overhead = prefix_capacity + category.size() + 2 + ending.size();
    if (text.size() > std::numeric_limits<std::ptrdiff_t>::max() - overhead)
    {
        return false;
    }

    const auto size = overhead + text.size();
    bytes.reset(new (std::nothrow) char[size]);
    if (!bytes)
    {
        return false;
    }

    auto* name = bytes.get() + prefix_capacity;
    auto* next = std::copy(category.begin(), category.end(), name);
    *next++ = ']';
    *next++ = ' ';
    auto* line_end = std::copy(text.begin(), text.end(), next);
    std::copy(ending.begin(), ending.end(), line_end);
    entry = {level,   {name, category.size()}, {next, text.size()}, {bytes.get(), size}, now,
             producer};
    return true;
}

/// @brief Prepend metadata after dequeuing, so overwritten messages never need formatting.
bool detail::message::format() noexcept
{
    using namespace std::chrono;
    static constexpr std::array names{"trace", "debug", "info", "warning", "error", "critical"};
    const auto now = entry.timestamp;
    const auto date = floor<days>(now);
    const year_month_day calendar{date};
    const hh_mm_ss time{floor<milliseconds>(now - date)};
    char prefix[prefix_capacity];
    const int length = std::snprintf(
        prefix, sizeof(prefix), "[%04d-%02u-%02u %02d:%02d:%02d.%03d] [thread %zu] [%s] [",
        static_cast<int>(calendar.year()), static_cast<unsigned>(calendar.month()),
        static_cast<unsigned>(calendar.day()), static_cast<int>(time.hours().count()),
        static_cast<int>(time.minutes().count()), static_cast<int>(time.seconds().count()),
        static_cast<int>(time.subseconds().count()), static_cast<std::size_t>(entry.thread_id),
        names[static_cast<std::size_t>(entry.level)]);
    if (length < 0 || static_cast<std::size_t>(length) >= sizeof(prefix))
    {
        return false;
    }

    const auto offset = prefix_capacity - static_cast<std::size_t>(length);
    std::copy_n(prefix, length, bytes.get() + offset);
    entry.formatted.remove_prefix(offset);
    return true;
}

/// @brief Rotate only after a successful flush. A failed operation leaves the record uncounted.
void logger::impl::deliver(detail::message& message) noexcept
{
    output_scope guard{this};
    if (!message.format())
    {
        ++errors;
        return;
    }

    const auto& record = message.entry;
    const auto text = record.formatted;
    if (options.rotation_bytes && bytes &&
        (text.size() > options.rotation_bytes || bytes > options.rotation_bytes - text.size()))
    {
        if (!output->flush() || !output->rotate(options.retained_files))
        {
            ++errors;
            return;
        }

        bytes = 0;
    }

    const bool accepted = output ? output->record(record)
                                 : std::fwrite(text.data(), 1, text.size(), stderr) == text.size();
    if (!accepted)
    {
        ++errors;
        return;
    }

    if (options.rotation_bytes)
    {
        bytes += text.size();
    }

    ++written;
}

/// @brief Flush failure is reported to the barrier without trying to log another message.
void logger::impl::flush_output() noexcept
{
    output_scope guard{this};
    if (output ? !output->flush() : std::fflush(stderr) != 0)
    {
        ++errors;
    }
}
} // namespace atlas::diagnostics
