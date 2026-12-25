/**
 * @file
 * @brief Nonblocking record reservations shared by retained scheduler storage.
 */

#pragma once

#include <atlas/jobs/job_policy.hpp>

#include <atomic>
#include <cstddef>
#include <memory>
#include <optional>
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
    std::optional<std::shared_ptr<admission_lease>> reserve(std::size_t records);
    /// @brief Try a direct reservation without throwing for expected backpressure.
    [[nodiscard]] std::optional<admission_lease> try_reserve_direct(std::size_t records) noexcept;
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
    admission_lease() = default; ///< Unlimited admission owns no accounting state.

    /// @brief Retain an already acquired reservation without allocating more storage.
    admission_lease(std::shared_ptr<admission_budget> budget, std::size_t records)
        : owner{std::move(budget)}, count{records}
    {
    }

    /// @brief Return capacity after all associated storage has been released.
    ~admission_lease()
    {
        if (owner)
        {
            owner->used.fetch_sub(count, std::memory_order_relaxed);
        }
    }

    /// @brief Reservations cannot be copied independently of their shared ownership.
    admission_lease(const admission_lease&) = delete;
    /// @brief Reservations cannot be reassigned.
    admission_lease& operator=(const admission_lease&) = delete;

    /// @brief Transfer an acquired charge without another allocation or reservation.
    admission_lease(admission_lease&& other) noexcept
        : owner{std::move(other.owner)}, count{std::exchange(other.count, 0)}
    {
    }

    /// @brief Release old ownership before adopting another acquired charge.
    admission_lease& operator=(admission_lease&& other) noexcept
    {
        if (this != &other)
        {
            if (owner)
            {
                owner->used.fetch_sub(count, std::memory_order_relaxed);
            }

            owner = std::move(other.owner);
            count = std::exchange(other.count, 0);
        }

        return *this;
    }

    explicit operator bool() const noexcept
    {
        return static_cast<bool>(owner);
    } ///< Has a charge.

    /// @brief Accounting state retained independently of the worker pool.
    std::shared_ptr<admission_budget> owner;
    /// @brief Total records reserved by this indivisible lease.
    std::size_t count{0};
};

/// @brief Reserve atomically before allocation and roll back allocation failures.
inline std::optional<admission_lease>
admission_budget::try_reserve_direct(std::size_t records) noexcept
{
    if (!limit || !records)
    {
        return admission_lease{};
    }

    auto self = weak_from_this().lock();
    if (!self)
    {
        return std::nullopt;
    }

    // These atomics account for storage only. Scheduler locks and terminal status
    // publication synchronize task data; a reservation does not publish user writes.
    auto previous = used.load(std::memory_order_relaxed);
    do
    {
        if (records > limit - previous)
        {
            rejected.fetch_add(1, std::memory_order_relaxed);
            return std::nullopt;
        }
    } while (!used.compare_exchange_weak(previous, previous + records, std::memory_order_relaxed));

    auto highest = peak.load(std::memory_order_relaxed);
    while (highest < previous + records &&
           !peak.compare_exchange_weak(highest, previous + records, std::memory_order_relaxed))
    {
    }

    return admission_lease{std::move(self), records};
}

/// @brief Only bounded graph and independent results require a shared lease.
inline std::optional<std::shared_ptr<admission_lease>>
admission_budget::reserve(std::size_t records)
{
    auto reservation = try_reserve_direct(records);
    if (!reservation)
    {
        return std::nullopt;
    }

    if (!*reservation)
    {
        return std::shared_ptr<admission_lease>{};
    }

    return std::make_shared<admission_lease>(std::move(*reservation));
}
} // namespace atlas::jobs::detail
