/**
 * @file
 * @brief UTF-8 validation and Chrome Trace Event JSON serialization to caller-owned streams.
 */

#include "profiling_state.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <locale>
#include <map>
#include <new>
#include <ostream>
#include <sstream>
#include <vector>

namespace atlas::diagnostics::detail
{
/// @brief Validate complete UTF-8 sequences, rejecting truncation, overlong forms and invalid code
/// points.
bool valid_utf8(std::string_view text) noexcept
{
    std::uint32_t code = 0, minimum = 0;
    int remaining = 0;
    for (const unsigned char byte : text)
    {
        if (remaining)
        {
            if ((byte & 0xc0U) != 0x80U)
            {
                return false;
            }

            code = (code << 6U) | (byte & 0x3fU);
            if (--remaining == 0 &&
                (code < minimum || code > 0x10ffffU || (code >= 0xd800U && code <= 0xdfffU)))
            {
                return false;
            }
        }
        else if (byte < 0x80U)
        {
            continue;
        }
        else if (byte >= 0xc2U && byte <= 0xdfU)
        {
            remaining = 1;
            code = byte & 0x1fU;
            minimum = 0x80;
        }
        else if (byte >= 0xe0U && byte <= 0xefU)
        {
            remaining = 2;
            code = byte & 0x0fU;
            minimum = 0x800;
        }
        else if (byte >= 0xf0U && byte <= 0xf4U)
        {
            remaining = 3;
            code = byte & 0x07U;
            minimum = 0x10000;
        }
        else
        {
            return false;
        }
    }

    return remaining == 0;
}

/// @brief Escape a validated UTF-8 string for JSON without changing caller stream formatting.
void write_json_string(std::ostream& output, std::string_view value)
{
    static constexpr char digits[] = "0123456789abcdef";
    output.put('"');
    for (const unsigned char byte : value)
    {
        switch (byte)
        {
            case '"':
                output << "\\\"";
                break;
            case '\\':
                output << "\\\\";
                break;
            case '\n':
                output << "\\n";
                break;
            case '\r':
                output << "\\r";
                break;
            case '\t':
                output << "\\t";
                break;
            default:
                if (byte < 32U)
                {
                    output << "\\u00" << digits[byte >> 4U] << digits[byte & 15U];
                }
                else
                {
                    output.put(static_cast<char>(byte));
                }
        }
    }

    output.put('"');
}

namespace
{
/// @brief Complete slices precede flow endpoints sharing their timestamp in importer order.
int phase_order(char phase)
{
    switch (phase)
    {
        case 'X':
            return 0;
        case 's':
            return 1;
        case 'f':
            return 2;
        default:
            return 3;
    }
}

/// @brief Complete slices precede their flow endpoints at equal timestamps.
void order_events(std::vector<captured_event>& events)
{
    std::stable_sort(events.begin(), events.end(),
                     [](const auto& left, const auto& right)
                     {
                         if (left.timestamp != right.timestamp)
                         {
                             return left.timestamp < right.timestamp;
                         }

                         const auto left_order = phase_order(left.phase);
                         const auto right_order = phase_order(right.phase);
                         if (left_order != right_order)
                         {
                             return left_order < right_order;
                         }

                         if (left.phase == 'X' && left.duration != right.duration)
                         {
                             return left.duration > right.duration;
                         }

                         return false;
                     });
}

/// @brief Serialize nanosecond timestamps as microseconds without losing fractional precision.
void write_microseconds(std::ostream& output, std::int64_t nanoseconds)
{
    const auto fraction = nanoseconds % 1000;
    output << nanoseconds / 1000 << '.' << fraction / 100 << (fraction / 10) % 10 << fraction % 10;
}
} // namespace

/// @brief Serialize one captured event with phase-specific fields and timing metadata.
bool write_event(std::ostream& output, std::uint32_t process, const captured_event& event,
                 std::uint64_t flow)
{
    output << "{\"name\":";
    write_json_string(output, event.name);
    output << ",\"cat\":";
    write_json_string(output, event.category);
    output << ",\"ph\":\"" << event.phase << "\",\"pid\":" << process << ",\"tid\":" << event.thread
           << ",\"ts\":";
    write_microseconds(output, event.timestamp);
    if (event.phase == 'X')
    {
        output << ",\"dur\":";
        write_microseconds(output, event.duration);
    }

    if (event.phase == 'i')
    {
        output << ",\"s\":\"t\"";
    }

    if (event.phase == 's' || event.phase == 'f')
    {
        output << ",\"id\":" << flow;
        if (event.phase == 'f')
        {
            output << ",\"bp\":\"e\"";
        }
    }

    output << ",\"args\":{";
    if (event.phase == 'C')
    {
        char buffer[64];
        const auto result = std::to_chars(buffer, buffer + sizeof(buffer), event.value);
        if (result.ec != std::errc{})
        {
            return false;
        }

        output << "\"value\":";
        output.write(buffer, result.ptr - buffer);
    }
    else
    {
        output << "\"id\":" << event.id << ",\"parent_id\":" << event.parent_id
               << ",\"priority\":" << event.priority << ",\"result\":";
        write_json_string(output, event.result);
        if (event.device_track)
        {
            output << ",\"device_track\":" << event.device_track;
        }

        if (!event.origin.empty())
        {
            output << ",\"origin\":";
            write_json_string(output, event.origin);
        }

        output << ",\"dependency_wait_ns\":" << event.dependency_wait.count()
               << ",\"queue_wait_ns\":" << event.queue_wait.count()
               << ",\"join_ns\":" << event.join.count() << ",\"total_ns\":" << event.total.count();
    }

    output << "}}";
    return output.good();
}
} // namespace atlas::diagnostics::detail

namespace atlas::diagnostics
{
/// @brief Copy bounded capture state and serialize Chrome Trace Event JSON to a caller-owned
/// stream.
bool profiler::write_chrome_trace(std::ostream& output) const
{
    if (!valid() || !output.good() || output.exceptions() != std::ios::goodbit)
    {
        return false;
    }

    std::unique_ptr<char[]> labels;
    std::vector<detail::captured_event> events;
    profile_statistics counts;
    {
        const std::lock_guard lock{impl_->mutex};
        counts = impl_->counts;
        if (counts.recorded)
        {
            labels.reset(new (std::nothrow) char[counts.string_bytes]);
            if (!labels)
            {
                return false;
            }

            auto* next = labels.get();
            events.assign(impl_->events.get(), impl_->events.get() + counts.recorded);
            for (auto& event : events)
            {
                event.copy_labels(next);
            }
        }
    }
    // Assign tracks in capture order before sorting. The producer path needs no registry.
    std::map<std::thread::id, std::uint64_t> threads;
    std::map<std::uint64_t, std::uint64_t> devices;
    for (auto& event : events)
    {
        const auto next = threads.size() + devices.size() + 1;
        event.thread = event.device_track
                           ? devices.try_emplace(event.device_track, next).first->second
                           : threads.try_emplace(event.producer, next).first->second;
    }

    detail::order_events(events);
    // Numeric flow IDs are document-local; provenance remains in the bounded event arguments.
    std::map<std::pair<std::string_view, std::uint64_t>, std::uint64_t> flows;
    // A local classic-locale stream avoids mutating caller formatting or emitting grouped numbers.
    std::ostringstream document;
    document.imbue(std::locale::classic());
    document << "{\"traceEvents\":[";
    bool first = true;
    for (const auto& [identity, track] : devices)
    {
        if (!first)
        {
            document << ',';
        }

        first = false;
        document << "{\"name\":\"thread_name\",\"ph\":\"M\",\"pid\":" << impl_->options.process_id
                 << ",\"tid\":" << track << ",\"args\":{\"name\":\"Device queue " << identity
                 << "\"}}";
    }

    for (const auto& event : events)
    {
        if (!first)
        {
            document << ',';
        }

        first = false;
        std::uint64_t flow = 0;
        if (event.phase == 's' || event.phase == 'f')
        {
            flow = flows
                       .emplace(std::pair<std::string_view, std::uint64_t>{event.origin, event.id},
                                flows.size() + 1)
                       .first->second;
        }

        if (!detail::write_event(document, impl_->options.process_id, event, flow))
        {
            return false;
        }
    }

    document << "],\"displayTimeUnit\":\"ms\",\"metadata\":{\"dropped\":" << counts.dropped
             << ",\"errors\":" << counts.errors << "}}";
    const auto bytes = document.view();
    if (!document ||
        bytes.size() > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max()))
    {
        return false;
    }

    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return output.good();
}
} // namespace atlas::diagnostics
