/** @file
 * @brief Shared admission, storage and ready-job ownership for one streamer.
 */
#pragma once
#include "buffer_memory.hpp"
#include "bundle_routes.hpp"
#include "file_io.hpp"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>

namespace atlas::streaming::detail
{
/// @brief Shared producer/consumer state used weakly by stop callbacks.
struct streamer_state;

/// @brief Allocation-free wake capability that cannot keep a queued request/state cycle alive.
struct io_wakeup
{
    /// @brief Non-owning state reference; a successful lock pins the backend through wake.
    std::weak_ptr<streamer_state> state;
    /// @brief Wake storage processing after a stop request, without touching its native containers.
    void operator()() const noexcept;
};

/// @brief Bounded assembly state for one logical bundle read.
struct bundle_read
{
    std::span<const bundle_chunk> remaining; ///< Intersecting chunks still to acquire, in order.
    std::shared_ptr<buffer_reservation> temporary{}; ///< Budget for the largest single transfer.
    std::shared_ptr<asset_bytes> output; ///< Private output until every chunk validates.
};

/// @brief A ticket owns no storage, result bytes or consumer callback.
struct ticket_state
{
    std::atomic<bool> ready{false};   ///< Publishes outcome and callback effects after retirement.
    std::condition_variable finished; ///< Coordinator deadlines and blocking waits.
    read_outcome outcome;             ///< Written before publishing the completion signal.
    std::mutex mutex;                 ///< Serialize notification registration with publication.
    bool claimed{};                   ///< At most one notification per ticket.
    std::function<void(read_outcome)> observer; ///< Optional one-shot notification.

    /// @brief Claim and invoke an early notification outside all internal locks.
    void notify();
};

/// @brief One accepted read retained until CPU delivery and admission retirement.
struct read_operation
{
    diagnostics::profiler::clock::time_point
        submitted{};                   ///< Start of the optional asynchronous lifetime event.
    std::thread::id submitting_thread; ///< Original caller for asynchronous correlation.
    /// @brief Owned logical asset range.
    read_request request;
    /// @brief Consumer callback, invoked only by CPU jobs.
    read_completion completion;
    /// @brief Explicit priority and cooperative cancellation signal.
    read_options options;
    /// @brief Output-byte reservation, shared with any retained result.
    std::shared_ptr<buffer_reservation> reservation;
    /// @brief Registered for queued and active file requests; destruction joins an executing stop
    /// callback.
    std::optional<std::stop_callback<io_wakeup>> cancellation_wakeup;
    std::shared_ptr<ticket_state> signal;        ///< Created once, before admission.
    read_errc failure_code{read_errc::io_error}; ///< Current acquisition stage on legacy failure.

    /// @brief Allocate the observation state before making this work visible.
    read_ticket ticket()
    {
        signal = std::make_shared<ticket_state>();
        return read_ticket{signal};
    }

    std::unique_ptr<bundle_read> bundle;          ///< Present only on a logical bundle read.
    std::shared_ptr<read_operation> bundle_owner; ///< Logical parent of one native chunk transfer.
};

/// @brief Create the next native transfer using the existing backend request shape.
std::shared_ptr<read_operation> bundle_transfer(const std::shared_ptr<read_operation>& parent);

/// @brief Shared catalog, allocator and worker-pool client retained by accepted work.
struct streamer_state : std::enable_shared_from_this<streamer_state>
{
    /// @brief Validate limits before starting persistent storage resources.
    streamer_state(jobs::job_system& scheduler, asset_catalog assets, streamer_limits budgets,
                   buffer_provider resource, std::unique_ptr<file_io> storage = {},
                   diagnostics::services destinations = {});
    /// @brief Check quotas and publish accepted work atomically with respect to draining.
    read_admission admit(read_request request, read_completion completion, read_options options,
                         std::optional<std::span<const bundle_chunk>> chunks);
    /// @brief Release reservations and publish a terminal ticket exactly once.
    void retire(const std::shared_ptr<read_operation>& operation);
    /// @brief Deliver prepared bytes/errors, containing callback exceptions and retiring once.
    void deliver(const std::shared_ptr<read_operation>& operation, acquisition result);
    /// @brief Dispatch capture-free ready work using the shared application's current job API.
    void schedule(const std::shared_ptr<read_operation>& operation,
                  std::optional<acquisition> prepared = std::nullopt);
    /// @brief Verify and copy one ready chunk, then enqueue the next transfer or deliver.
    void continue_bundle(const std::shared_ptr<read_operation>& operation,
                         std::optional<acquisition> result);
    /// @brief Acquire file bytes off the CPU pool and enqueue only ready completion work.
    void run_io();
    /// @brief Copy memory serially or through joined disjoint children without waiting on workers.
    void read_memory(jobs::job_context& context, const std::shared_ptr<read_operation>& operation);
    /// @brief Borrowed pool used only for runtime load observations; must outlive draining.
    jobs::job_system& jobs;
    diagnostics::services destinations; ///< Immutable endpoints retained until all work retires.
    /// @brief Injected non-owning dispatch capability; no consumer-owned CPU pool is created.
    jobs::job_dispatcher dispatcher;
    /// @brief Immutable logical source registrations.
    const asset_catalog catalog;
    /// @brief Immutable validated budgets and grain policy.
    const streamer_limits limits;
    /// @brief Shared byte accounting and payload resource.
    std::shared_ptr<buffer_memory> memory;
    std::shared_ptr<buffer_memory>
        bundle_memory; ///< Separate chunk transfer and decoder accounting.
    /// @brief Selected backend owned through all pending storage and stop-callback activity.
    std::unique_ptr<file_io> files;
    /// @brief Protects admission, queue and terminal counters.
    mutable std::mutex mutex;
    /// @brief Wakes the coordinator when all accepted deliveries retire.
    std::condition_variable idle;
    /// @brief FIFO disk requests; CPU priority is applied after acquisition.
    std::deque<std::shared_ptr<read_operation>> queue;
    /// @brief Terminal storage error; later file requests are delivered as errors without
    /// enqueueing.
    std::optional<read_failure> storage_failure;
    /// @brief Current storage occupancy, including submission and pending OS requests.
    std::atomic<std::size_t> io_in_flight{0};
    /// @brief High-water storage occupancy, updated only by the I/O owner.
    std::atomic<std::size_t> peak_io_in_flight{0};
    /// @brief Accepted operations not yet retired.
    std::size_t pending{0};
    std::size_t notifying{};       ///< Early ticket notifications still draining.
    std::size_t bundle_pending{0}; ///< Logical bundle reads that can still submit storage work.
    /// @brief Retired operation count, guarded by mutex.
    std::size_t completed{0};
    /// @brief Retired acquisition/cancellation/callback failure count, guarded by mutex.
    std::size_t failed{0};
    /// @brief Serial memory-copy path observations.
    std::atomic<std::size_t> serial_copies{0};
    /// @brief Parallel memory-copy path observations.
    std::atomic<std::size_t> parallel_copies{0};
    /// @brief Whether admission is open.
    bool accepting{true};
};
} // namespace atlas::streaming::detail
