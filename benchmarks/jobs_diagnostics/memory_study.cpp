/** @file @brief Fixed-label admission ownership census; never a primary timing benchmark. */
#include "memory_counter.hpp"
#include <atlas/jobs/job_system.hpp>
#include <cstdio>
#include <latch>
#include <memory>
#include <vector>

namespace atlas::jobs_diagnostics::benchmarks
{
namespace
{
#if defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL != 0
/// @brief Checked string forwarding can allocate before admission.
constexpr bool checked_stl = true;
#else
/// @brief Primary Release measurements use unchecked standard types.
constexpr bool checked_stl = false;
#endif
/// @brief Verify default/overaligned observations and late frees across generation boundaries.
bool verify_counter()
{
    const auto first = begin_memory_census();
    if (!first)
    {
        return false;
    }

    const auto aligned_delete = [](void* pointer)
    {
        ::operator delete(pointer, std::align_val_t{64});
    };
    /// @brief Early verification failure still releases its separately aligned allocation.
    std::unique_ptr<void, decltype(aligned_delete)> aligned{
        ::operator new(37, std::align_val_t{64}), aligned_delete};
    const auto second = begin_memory_census();
    if (!second)
    {
        return false;
    }

    const auto array_delete = [](void* pointer)
    {
        ::operator delete[](pointer);
    };
    /// @brief Explicit array request avoids optimizer-elided new expressions.
    std::unique_ptr<void, decltype(array_delete)> array{::operator new[](11), array_delete};
    const auto ordinary_delete = [](void* pointer)
    {
        ::operator delete(pointer);
    };
    /// @brief Verify the implementation's default-new alignment separately from max_align_t.
    std::unique_ptr<void, decltype(ordinary_delete)> ordinary{::operator new(5), ordinary_delete};
    pause_memory_census();
    if (reinterpret_cast<std::uintptr_t>(aligned.get()) % 64 ||
        reinterpret_cast<std::uintptr_t>(ordinary.get()) % __STDCPP_DEFAULT_NEW_ALIGNMENT__ ||
        read_memory_census(first).live != 37 || read_memory_census(second).live != 16)
    {
        std::fputs("Memory observer lost extent, alignment or generation\n", stderr);
        return false;
    }

    aligned.reset();
    array.reset();
    ordinary.reset();
    if (read_memory_census(first).live || read_memory_census(second).live ||
        read_memory_census(first).calls != 1 || read_memory_census(second).calls != 2 ||
        read_memory_census(first).frees != 1 || read_memory_census(second).frees != 2)
    {
        std::fputs("Memory observer lost late ownership release\n", stderr);
        return false;
    }

    return true;
}

/// @brief Checked string forwarding may allocate transient proxies; all modes must retain no bytes.
bool verify_rejections(const memory_snapshot& fill, const memory_snapshot& rejected,
                       std::size_t failures, std::size_t admitted, std::size_t capacity)
{
    if constexpr (!checked_stl)
    {
        if (rejected.calls != fill.calls || rejected.requested != fill.requested)
        {
            std::fputs("Unchecked admission rejection allocated storage\n", stderr);
            return false;
        }
    }

    if (failures != 1024 || admitted != capacity || rejected.live != fill.live)
    {
        std::fputs("Admission rejection retained storage or lost capacity\n", stderr);
        return false;
    }

    return true;
}

/// @brief Release borrowed gates and join accepted jobs on every return path.
struct release_scope
{
    jobs::job_system* pool; ///< Coordinator drains before borrowed latch destruction on failure.
    std::latch* release;    ///< Sole coordinator decrements this gate once.
    bool joined{false};     ///< Normal completion has already retired every borrowed body.

    void open()
    {
        if (!release->try_wait())
        {
            release->count_down();
        }
    } ///< Idempotent on this one coordinator.

    ~release_scope()
    {
        open();
        if (!joined)
        {
            (void)pool->try_shutdown();
        }
    } ///< Workers stop before latches leave scope after an early exit.
};

/// @brief Hold every worker before saturating the remaining admission records.
bool fill_pool(jobs::job_system& pool, std::vector<jobs::task_handle>& retained,
               std::size_t workers, std::latch& started, release_scope& cleanup)
{
    /// @brief Both latches are retained through complete worker/payload retirement.
    struct input
    {
        std::latch* started; ///< Signal every worker is held before filling the queue.
        std::latch* release; ///< Open outside CPU work after the ownership snapshot.
    };

    for (std::size_t index = 0; index < workers; ++index)
    {
        retained[index] = pool.dispatcher().try_run("hold", input{&started, cleanup.release},
                                                    [](jobs::job_context&, input& data)
                                                    {
                                                        data.started->count_down();
                                                        data.release->wait();
                                                    });
        if (!retained[index].admission().has_value())
        {
            return false;
        }
    }

    started.wait();
    for (std::size_t index = workers; index < retained.size(); ++index)
    {
        retained[index] = pool.dispatcher().try_fence("root", {});
        if (!retained[index].admission().has_value())
        {
            return false;
        }
    }

    return true;
}

/// @brief Retire client handles and wait until the dispatcher has reclaimed every record.
bool retire_handles(jobs::job_system& pool, std::vector<jobs::task_handle>& retained)
{
    for (auto& handle : retained)
    {
        if (!handle.wait_result().has_value())
        {
            return false;
        }

        handle = {};
    }

    return pool.try_wait_idle().has_value();
}

/// @brief Keep payloads/labels fixed to distinguish requested scheduler storage from client data.
bool sample(std::size_t capacity, std::size_t workers)
{
    /// @brief Host result slots are allocated before observing pool/task storage.
    std::vector<jobs::task_handle> retained(capacity);
    jobs::job_system_options options;
    options.worker_count = workers;
    options.max_admission_records = capacity;
    const auto fixed_generation = begin_memory_census();
    if (!fixed_generation)
    {
        return false;
    }

    auto pool = std::make_unique<jobs::job_system>(options);
    if (!pool->initialization().has_value() ||
        !pool->dispatcher().try_fence("warm", {}).wait_result().has_value() ||
        !pool->try_wait_idle().has_value())
    {
        return false;
    }

    pause_memory_census();
    const auto fixed = read_memory_census(fixed_generation);
    for (int wave = 0; wave < 3; ++wave)
    {
        std::latch started{static_cast<std::ptrdiff_t>(workers)}, release{1};
        release_scope cleanup{pool.get(), &release};

        const auto generation = begin_memory_census();
        if (!generation)
        {
            return false;
        }

        if (!fill_pool(*pool, retained, workers, started, cleanup))
        {
            return false;
        }

        const auto fill = read_memory_census(generation);
        std::size_t rejected = 0;
        for (std::size_t attempt = 0; attempt < 1024; ++attempt)
        {
            const auto refusal = pool->dispatcher().try_fence("rejected", {}).admission();
            const auto* error = refusal.error_if();
            if (error && error->code == jobs::job_errc::capacity_exceeded)
            {
                ++rejected;
            }
        }

        pause_memory_census();
        const auto reject = read_memory_census(generation);
        if (!verify_rejections(fill, reject, rejected, pool->statistics().admission_records,
                               capacity))
        {
            return false;
        }

        cleanup.open();
        if (!pool->try_wait_idle().has_value())
        {
            return false;
        }

        const auto terminal = read_memory_census(generation);
        if (!retire_handles(*pool, retained))
        {
            return false;
        }

        const auto drained = read_memory_census(generation);
        cleanup.joined = true;
        if (drained.live || pool->statistics().admission_records)
        {
            std::fputs("Admission recovery retained task storage\n", stderr);
            return false;
        }

        std::printf("<sample capacity=\"%zu\" workers=\"%zu\" wave=\"%d\" calls=\"%zu\" "
                    "requested_bytes=\"%zu\" peak_live_bytes=\"%zu\" filled_live_bytes=\"%zu\" "
                    "terminal_live_bytes=\"%zu\" drained_live_bytes=\"%zu\" rejected=\"%zu\" "
                    "fixed_live_bytes=\"%zu\" fixed_peak_bytes=\"%zu\" "
                    "rejection_calls=\"%zu\" rejection_requested_bytes=\"%zu\"/>\n",
                    capacity, workers, wave, fill.calls, fill.requested, reject.peak, fill.live,
                    terminal.live, drained.live, rejected, fixed.live, fixed.peak,
                    reject.calls - fill.calls, reject.requested - fill.requested);
    }

    pool.reset();
    if (read_memory_census(fixed_generation).live)
    {
        std::fputs("Pool teardown retained measured setup storage\n", stderr);
        return false;
    }

    return true;
}
} // namespace
} // namespace atlas::jobs_diagnostics::benchmarks

/// @brief A standalone instrumented allocator cannot perturb other timing executables.
int main()
{
    using namespace atlas::jobs_diagnostics::benchmarks;
    if (!verify_counter())
    {
        pause_memory_census();
        return 1;
    }

    std::printf("<job_memory_study schema_version=\"1\" observer_header_bytes=\"%zu\" "
                "primary_timing=\"0\" checked_stl=\"%d\">\n",
                memory_observer_header_bytes(), static_cast<int>(checked_stl));
    for (const auto capacity : {64U, 1024U})
    {
        for (const auto workers : {1U, 4U})
        {
            if (!sample(capacity, workers))
            {
                pause_memory_census();
                return 1;
            }
        }
    }

    std::puts("</job_memory_study>");
    return 0;
}
