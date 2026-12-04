/**
 * @file
 * @brief Nonblocking record reservations shared by retained scheduler storage.
 */

#pragma once

#include <atlas/jobs/job_policy.hpp>

#include <atomic>
#include <cstddef>
#include <memory>
#include <utility>

namespace atlas::jobs::detail
{
/// @brief Shared reservation retained by task storage and cycle markers.
struct admission_lease;

/// @brief Runtime-independent accounting; retained handles may outlive the scheduler.
struct admission_budget : std::enable_shared_from_this<admission_budget>
{
    /// @brief Configure the shared record limit; zero disables reservations.
    explicit admission_budget(std::size_t capacity) : limit{capacity}
    {
    }

    /// @brief Reserve before preparing storage, or reject without waiting for workers.
    std::shared_ptr<admission_lease> reserve(std::size_t records);

    /// @brief Configured record limit, immutable after construction.
    const std::size_t limit;
    /// @brief Reservations in preparation, execution or retained results/markers.
    std::atomic<std::size_t> used{0};
    /// @brief Highest simultaneous record reservation count.
    std::atomic<std::size_t> peak{0};
    /// @brief Attempts rejected because their reservation did not fit.
    std::atomic<std::size_t> rejected{0};
};

/// @brief Release a reservation only after its last owning storage record is destroyed.
struct admission_lease
{
    /// @brief Retain an already acquired reservation without allocating more storage.
    admission_lease(std::shared_ptr<admission_budget> budget, std::size_t records)
        : owner{std::move(budget)}, count{records}
    {
    }

    /// @brief Return capacity after all associated storage has been released.
    ~admission_lease()
    {
        owner->used.fetch_sub(count, std::memory_order_relaxed);
    }

    /// @brief Reservations cannot be copied independently of their shared ownership.
    admission_lease(const admission_lease&) = delete;
    /// @brief Reservations cannot be reassigned.
    admission_lease& operator=(const admission_lease&) = delete;

    /// @brief Accounting state retained independently of the worker pool.
    const std::shared_ptr<admission_budget> owner;
    /// @brief Total records reserved by this indivisible lease.
    const std::size_t count;
};

/// @brief Reserve atomically before allocation and roll back allocation failures.
inline std::shared_ptr<admission_lease> admission_budget::reserve(std::size_t records)
{
    if (!limit || !records)
    {
        return {};
    }

    // These atomics account for storage only. Scheduler locks and terminal status
    // publication synchronize task data; a reservation does not publish user writes.
    auto previous = used.load(std::memory_order_relaxed);
    do
    {
        if (records > limit - previous)
        {
            rejected.fetch_add(1, std::memory_order_relaxed);
            throw job_capacity_exceeded{};
        }
    } while (!used.compare_exchange_weak(previous, previous + records, std::memory_order_relaxed));

    auto highest = peak.load(std::memory_order_relaxed);
    while (highest < previous + records &&
           !peak.compare_exchange_weak(highest, previous + records, std::memory_order_relaxed))
    {
    }

    try
    {
        return std::make_shared<admission_lease>(shared_from_this(), records);
    }
    catch (...)
    {
        used.fetch_sub(records, std::memory_order_relaxed);
        throw;
    }
}
} // namespace atlas::jobs::detail
