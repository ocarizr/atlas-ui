/** @file @brief Compare bounded asynchronous queue reservation and populated message ownership. */
#include "memory_counter.hpp"
#include <atlas/diagnostics/logging.hpp>
#include <chrono>
#include <cstdio>
#include <semaphore>

namespace atlas::jobs_diagnostics::benchmarks
{
namespace
{
/// @brief Only the backend thread waits. No log text is copied into the test output.
class gated_sink final : public diagnostics::log_output
{
  public:
    bool append(std::string_view text) noexcept override
    {
        if (first_)
        {
            first_ = false;
            entered.release();
            resume.acquire();
        }

        return !text.empty();
    } ///< Keep the first message in flight until both queue snapshots are complete.

    bool flush() noexcept override
    {
        return true;
    } ///< No separate sink storage.

    std::binary_semaphore entered{0}, resume{0}; ///< Synchronize the backend and coordinator.
  private:
    bool first_ = true; ///< Only the single consumer accesses this flag.
};

/// @brief The logger must never join a backend still waiting on this scope.
struct release_backend
{
    gated_sink& sink; ///< The logger and caller both retain this sink.

    ~release_backend()
    {
        sink.resume.release();
    } ///< Also release on timeout or failed admission.
};

/// @brief At equal message size, overwriting the full ring must leave its live extent unchanged.
bool backlog(std::size_t capacity, std::size_t bytes)
{
    const std::string text(bytes, 'x');
    auto output = std::make_shared<gated_sink>();
    const auto setup = begin_memory_census();
    memory_snapshot fixed{}, filled{}, replaced{};
    std::size_t payload{};
    {
        diagnostics::logger log{{.queue_capacity = capacity, .category_levels = {}}, output};
        pause_memory_census();
        fixed = read_memory_census(setup);
        const auto write = [&]
        {
            return log.write(diagnostics::log_level::info, "audit", text);
        };
        {
            const release_backend guard{*output};
            if (!setup || !log.valid() || !write() ||
                !output->entered.try_acquire_for(std::chrono::seconds{5}))
            {
                return false;
            }

            payload = begin_memory_census();
            for (std::size_t index = 0; index < 2 * capacity; ++index)
            {
                if (!write())
                {
                    return false;
                }

                if (index + 1 == capacity)
                {
                    filled = read_memory_census(payload);
                }
            }

            pause_memory_census();
            replaced = read_memory_census(payload);
            // Admission owns the replacement before releasing the oldest queued record.
            if (!payload || !filled.live || filled.live != replaced.live ||
                replaced.peak > filled.live + filled.live / capacity ||
                log.statistics().dropped != capacity)
            {
                return false;
            }
        }
        if (!log.flush() || read_memory_census(payload).live)
        {
            return false;
        }

        const auto stats = log.statistics();
        if (stats.submitted != 2 * capacity + 1 || stats.written != capacity + 1 || stats.errors)
        {
            return false;
        }
    }
    std::printf("%zu,%zu,%zu,%zu,%zu,%zu,%zu,%zu\n", capacity, bytes, fixed.live, replaced.calls,
                filled.live, replaced.live, replaced.peak, read_memory_census(payload).live);
    return !read_memory_census(setup).live && !read_memory_census(payload).live;
}
} // namespace

/// @brief Each sample starts an isolated logger and joins it before the next sample.
int audit_backlog()
{
    std::puts("capacity,message_bytes,setup_live,calls,full_live,replaced_live,peak,retired");
    for (const auto capacity : {8U, 128U})
    {
        for (const auto bytes : {32U, 1024U})
        {
            if (!backlog(capacity, bytes))
            {
                pause_memory_census();
                std::fprintf(stderr, "Log backlog failed for %u slots and %u bytes\n", capacity,
                             bytes);
                return 1;
            }
        }
    }

    return 0;
}
} // namespace atlas::jobs_diagnostics::benchmarks
