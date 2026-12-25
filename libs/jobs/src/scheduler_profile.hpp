/** @file @brief Allocation-free optional histograms and a condition-compatible measured mutex. */
#pragma once
#include <atlas/jobs/scheduler_profile.hpp>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace atlas::jobs::detail
{
/// @brief Relaxed counters observe costs only; scheduler synchronization publishes task data.
struct atomic_distribution
{
    std::atomic<std::uint64_t> count{0}, total{0}, maximum{0}; ///< Aggregate wall intervals.
    std::array<std::atomic<std::uint64_t>, 64> buckets{};      ///< Fixed log2 interval counts.

    /// @brief Add one nonnegative elapsed interval without allocating or taking another lock.
    void add(std::uint64_t ns) noexcept
    {
        count.fetch_add(1, std::memory_order_relaxed);
        total.fetch_add(ns, std::memory_order_relaxed);
        auto previous = maximum.load(std::memory_order_relaxed);
        while (previous < ns &&
               !maximum.compare_exchange_weak(previous, ns, std::memory_order_relaxed))
        {
        }

        const auto bucket = ns == 0 ? 0U : std::bit_width(ns) - 1U;
        buckets[bucket].fetch_add(1, std::memory_order_relaxed);
    }

    /// @brief Copy independent atomics; shutdown makes the counters quiescent.
    duration_distribution snapshot() const noexcept
    {
        duration_distribution result;
        result.count = count.load(std::memory_order_relaxed);
        result.total_ns = total.load(std::memory_order_relaxed);
        result.maximum_ns = maximum.load(std::memory_order_relaxed);
        for (std::size_t index = 0; index < buckets.size(); ++index)
        {
            result.buckets[index] = buckets[index].load(std::memory_order_relaxed);
        }

        return result;
    }
};

/// @brief Per-runtime opt-in storage; no producer writes to a global recorder.
struct scheduler_profile
{
    using clock =
        std::chrono::steady_clock; ///< Extra diagnostic clock, separate from public timing.
    /// @brief Fixed per-stage histograms allocated only for profiled runtimes.
    std::array<atomic_distribution, static_cast<std::size_t>(scheduler_metric::count)> metrics;
    std::atomic<std::uint64_t> notify_one{0}, notify_all{0}; ///< Explicit worker-condition signals.
    /// @brief Separate coordinator progress-condition broadcasts.
    std::atomic<std::uint64_t> coordinator_notify_all{0};
    /// @brief Calls into the worker condition/stop-token wait machinery.
    std::atomic<std::uint64_t> wait_calls{0};
    /// @brief Per-waiter task/mailbox signals, distinct from idle-group broadcasts.
    std::atomic<std::uint64_t> coordinator_notify_one{0};
    std::atomic<std::uint64_t> parks{0}, wake_checks{0},
        empty_checks{0}; ///< Worker wait observations.

    /// @brief Attribute an elapsed interval to one independently measured scheduler stage.
    void record(scheduler_metric metric, clock::time_point start) noexcept
    {
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - start);
        metrics[static_cast<std::size_t>(metric)].add(static_cast<std::uint64_t>(ns.count()));
    }

    /// @brief Read counters without perturbing the scheduler mutex distribution.
    scheduler_profile_report snapshot() const noexcept
    {
        scheduler_profile_report result;
        result.enabled = true;
        result.storage_bytes = sizeof(*this);
        for (std::size_t index = 0; index < metrics.size(); ++index)
        {
            result.metrics[index] = metrics[index].snapshot();
        }

        result.notify_one = notify_one.load(std::memory_order_relaxed);
        result.notify_all = notify_all.load(std::memory_order_relaxed);
        result.worker_parks = parks.load(std::memory_order_relaxed);
        result.worker_wake_checks = wake_checks.load(std::memory_order_relaxed);
        result.empty_wake_checks = empty_checks.load(std::memory_order_relaxed);
        result.coordinator_notify_all = coordinator_notify_all.load(std::memory_order_relaxed);
        result.worker_wait_calls = wait_calls.load(std::memory_order_relaxed);
        result.coordinator_notify_one = coordinator_notify_one.load(std::memory_order_relaxed);
        return result;
    }
};

/// @brief Measure only explicitly enabled intervals, including exceptional exits.
class scheduler_profile_scope
{
  public:
    /// @brief Borrow runtime diagnostic storage for one nested wall interval.
    scheduler_profile_scope(scheduler_profile* profile, scheduler_metric metric) noexcept
        : profile_{profile}, metric_{metric},
          start_{profile ? scheduler_profile::clock::now() : scheduler_profile::clock::time_point{}}
    {
    }

    /// @brief Commit the interval to its fixed histogram when profiling was requested.
    ~scheduler_profile_scope()
    {
        if (profile_)
        {
            profile_->record(metric_, start_);
        }
    }

    scheduler_profile_scope(const scheduler_profile_scope&) = delete; ///< Unique scope ownership.
    scheduler_profile_scope&
    operator=(const scheduler_profile_scope&) = delete; ///< No reassignment.

  private:
    scheduler_profile* profile_;                 ///< Borrowed storage outliving the operation.
    scheduler_metric metric_;                    ///< Independently measured stage.
    scheduler_profile::clock::time_point start_; ///< Empty when disabled.
};

/// @brief BasicLockable wrapper; condition waits end a hold and measure each reacquisition.
class scheduler_mutex
{
  public:
    /// @brief Read while owning this mutex to distinguish predicate retries from wait
    /// reacquisition.
    std::uint64_t acquisition_sequence() const noexcept
    {
        return acquisition_sequence_;
    }

    /// @brief Bind immutable optional profiling storage before workers start.
    explicit scheduler_mutex(scheduler_profile* profile) : profile_{profile}
    {
    }

    /// @brief Acquire the real scheduler mutex; the disabled path reads no diagnostic clock.
    void lock()
    {
        if (!profile_)
        {
            mutex_.lock();
            return;
        }

        const auto start = scheduler_profile::clock::now();
        const bool contended = !mutex_.try_lock();
        if (contended)
        {
            mutex_.lock();
        }

        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
            scheduler_profile::clock::now() - start);
        const auto ns = static_cast<std::uint64_t>(elapsed.count());
        profile_->metrics[static_cast<std::size_t>(scheduler_metric::lock_wait)].add(ns);
        if (contended)
        {
            profile_->metrics[static_cast<std::size_t>(scheduler_metric::contended_lock_wait)].add(
                ns);
        }

        acquired_ = scheduler_profile::clock::now();
        ++acquisition_sequence_;
    }

    /// @brief Record ownership duration before releasing; parked time is excluded.
    void unlock()
    {
        if (profile_)
        {
            profile_->record(scheduler_metric::lock_hold, acquired_);
        }

        mutex_.unlock();
    }

  private:
    friend class coordinator_waiter; ///< Only unprofiled condition waits may adapt the native lock.

    /// @brief Release/reacquire the already owned native mutex without an auxiliary heap lock.
    void wait_unprofiled(std::condition_variable& condition)
    {
        /// @brief The caller retains ownership even if the native wait fails.
        struct borrowed_lock
        {
            std::unique_lock<std::mutex> lock; ///< Native adapter for the caller's mutex.

            /// @brief Return ownership of the mutex to the scheduler without unlocking it.
            ~borrowed_lock()
            {
                lock.release();
            }
        };

        borrowed_lock native{std::unique_lock{mutex_, std::adopt_lock}};
        condition.wait(native.lock);
    }

    scheduler_profile* profile_; ///< Immutable borrowed profile state; null in ordinary operation.
    std::mutex mutex_;           ///< Actual execution-state synchronization primitive.
    scheduler_profile::clock::time_point acquired_; ///< Protected by mutex ownership.
    std::uint64_t acquisition_sequence_{0}; ///< Profile-only ownership generations, under mutex.
};
} // namespace atlas::jobs::detail
