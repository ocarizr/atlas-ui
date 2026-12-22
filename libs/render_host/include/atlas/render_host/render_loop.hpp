/**
 * @file
 * @brief Application-owned render coordination with bounded immutable frame handoff.
 */
#pragma once
#include <atlas/diagnostics/instrumentation.hpp>
#include <atlas/result/result.hpp>
#include <atlas/window/window.hpp>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace atlas::render_host
{
/// @brief Worker boundary at which the first failure originated.
enum class loop_phase : std::uint8_t
{
    pending, ///< The worker has not published a terminal outcome.
    factory, ///< Construct the render handler.
    render,  ///< Consume a single accepted snapshot.
    drain,   ///< Finish outstanding graphics work.
    shutdown ///< Final handler checks and teardown.
};

/// @brief Bounded render-host cause, independent of any retained legacy exception.
enum class loop_errc : std::uint8_t
{
    not_ready,       ///< Completion is still pending.
    missing_handler, ///< The factory returned an empty pointer.
    legacy_exception ///< A callback unwound at the indicated phase.
};

/// @brief Stable failure identity, copied only after completed cleanup.
struct loop_error
{
    loop_phase phase = loop_phase::pending; ///< Original worker operation.
    loop_errc code = loop_errc::not_ready;  ///< Failure classification.
    std::uint64_t frame_id = 0;             ///< Accepted frame ID for render failures only.
};

using loop_result = atlas::result<void, loop_error>; ///< Repeatable coordinator observation.

/// @brief Explicit frame lead and shutdown diagnostics; executing work is additional to queue
/// capacity.
struct loop_options
{
    std::size_t capacity = 2; ///< At most this many queued snapshots, plus one executing.
    std::uint32_t drain_timeout_ms =
        15000; ///< Diagnostic deadline while the owner continues pumping.
};

/// @brief Thread-safe observational handoff counters.
struct loop_statistics
{
    std::uint64_t accepted = 0;  ///< Successfully admitted identities.
    std::uint64_t completed = 0; ///< Successfully processed snapshots.
    std::uint64_t failed = 0;    ///< Accepted snapshots whose render body failed.
    std::uint64_t discarded = 0; ///< Queued snapshots discarded after a render failure.
    std::size_t queued = 0;      ///< Currently queued snapshots.
    std::size_t peak_queued = 0; ///< Highest observed pending count.
};

/// @brief One immutable CPU packet type per queue, factory and handler.
template <class packet> struct frame_channel;

namespace detail
{
/// @brief Shared thread lifecycle and ring indices. Only a matching channel can start or feed it.
class coordinator
{
    template <class> friend struct render_host::frame_channel;

    /// @brief Worker operations on typed storage. No packet crosses this interface.
    struct transport
    {
        virtual bool initialize() = 0; ///< Construct the handler on the worker.
        virtual std::uint64_t
        take(std::size_t index) noexcept = 0; ///< Take and identify one frame.
        virtual void render() = 0;   ///< Consume and release the current frame outside the lock.
        virtual void drain() = 0;    ///< Finish graphics work on the worker.
        virtual void shutdown() = 0; ///< Final cleanup even after a failed drain.
        virtual void clear() noexcept = 0; ///< Destroy handler and abandoned packets before done.
      protected:
        ~transport() = default; ///< Owned directly by the typed loop.
    };

    coordinator(bool factory, loop_options options,
                diagnostics::services destinations); ///< Validate before allocating slots.
    ~coordinator();                ///< Join before the typed storage can be destroyed.
    void start(transport& frames); ///< Called after bounded slot allocation.
    bool try_submit(std::uint64_t id,
                    const std::function<void(std::size_t)>& store); ///< Commit one slot under lock.
    void request_stop();                                            ///< Close admission.
    bool finished() const noexcept;                                 ///< Observe worker cleanup.
    loop_result outcome() const noexcept; ///< Acquire a published outcome without blocking.
    loop_result try_stop_and_join(const std::function<void()>& pump); ///< Drain and report.
    void stop_and_join(const std::function<void()>& pump);            ///< Drain with native events.
    loop_statistics statistics() const;                               ///< Snapshot counters.

    class impl;                  ///< Private synchronization, thread and failure state.
    std::unique_ptr<impl> impl_; ///< Stable through joined shutdown.
};
} // namespace detail

/// @brief Producers and consumers agree on the packet before any frame is admitted.
template <class packet> struct frame_channel
{
    /// @brief Main-thread values with optional content safe to destroy on either handoff thread.
    struct snapshot
    {
        std::uint64_t id = 0;                    ///< Positive increasing identity.
        window::window_state window;             ///< Dimensions, visibility and close state.
        std::shared_ptr<const packet> content{}; ///< Immutable through consumption or discard.
    };

    /// @brief Created, called and destroyed on the dedicated render thread.
    class handler
    {
      public:
        virtual ~handler() = default; ///< Release graphics before the native window owner exits.
        virtual void render(const snapshot& frame) = 0; ///< Consume one immutable snapshot.

        virtual void drain()
        {
        } ///< Wait for GPU work after the last frame, including after render failure.

        virtual void shutdown()
        {
        } ///< Final checks and cleanup even if drain failed. Never assume GPU completion here.
    };

    using factory = std::function<std::unique_ptr<handler>()>; ///< Runs on the render thread.

    /// @brief Main-owned bounded FIFO with one persistent render thread.
    class loop
    {
      public:
        explicit loop(factory create, loop_options options = {},
                      diagnostics::services destinations = {})
            : frames_(std::move(create)),
              control_(bool(frames_.create), options, std::move(destinations))
        {
            frames_.queue.resize(options.capacity);
            control_.start(frames_);
        } ///< Validate limits and allocate all slots before starting the worker.

        loop(const loop&) = delete;            ///< One main-thread lifecycle owner.
        loop& operator=(const loop&) = delete; ///< Storage must stay at a stable address.

        bool try_submit(snapshot frame)
        {
            auto store = [&](std::size_t index) noexcept
            {
                frames_.queue[index] = std::move(frame);
            };
            return control_.try_submit(frame.id, std::ref(store));
        } ///< Store synchronously without allocating or retaining a callback on rejection.

        void request_stop()
        {
            control_.request_stop();
        } ///< Close admission and drain accepted frames.

        bool finished() const noexcept
        {
            return control_.finished();
        } ///< Published after worker cleanup.

        [[nodiscard]] loop_result outcome() const noexcept
        {
            return control_.outcome();
        } ///< Obtain the first failure or success after cleanup, or not_ready before publication.

        [[nodiscard]] loop_result try_stop_and_join(const std::function<void()>& pump)
        {
            return control_.try_stop_and_join(pump);
        } ///< Owner-only pumping join. Worker failures are returned. Pump exceptions propagate.

        void stop_and_join(const std::function<void()>& pump)
        {
            control_.stop_and_join(pump);
        } ///< Keep pumping native events, join and propagate the original failure.

        loop_statistics statistics() const
        {
            return control_.statistics();
        } ///< Observe queue bounds and processing outcomes.

      private:
        /// @brief The only storage shared with the worker is the fixed ring of typed snapshots.
        struct storage final : detail::coordinator::transport
        {
            explicit storage(factory make) : create(std::move(make))
            {
            } ///< Bind the matching handler factory.

            bool initialize() override
            {
                consumer = create();
                return bool(consumer);
            } ///< Retain factory captures through handler destruction.

            std::uint64_t take(std::size_t index) noexcept override
            {
                current = std::move(queue[index]);
                return current.id;
            } ///< Free the slot before rendering.

            void render() override
            {
                const auto frame = std::move(current);
                consumer->render(frame);
            } ///< Release the packet on return or unwinding.

            void drain() override
            {
                consumer->drain();
            } ///< Drain thread-affine work.

            void shutdown() override
            {
                consumer->shutdown();
            } ///< Finalize before handler destruction.

            void clear() noexcept override
            {
                consumer.reset();
                queue.clear();
                create = nullptr;
            } ///< Called only after admission closes, outside all queue locks.

            factory create;                    ///< Invoked once.
            std::unique_ptr<handler> consumer; ///< Worker owned.
            std::vector<snapshot> queue;       ///< Access slots only under the queue lock.
            snapshot current;                  ///< Worker-owned executing frame.
        };

        storage frames_;              ///< Outlives the worker even during fallback destruction.
        detail::coordinator control_; ///< Destroyed first to stop and join.
    };
};

/// @brief Window-only users need no application payload.
struct empty_packet final
{
};

using frame_snapshot = frame_channel<empty_packet>::snapshot; ///< Window-only snapshot.
using frame_handler = frame_channel<empty_packet>::handler;   ///< Window-only handler.
using frame_factory = frame_channel<empty_packet>::factory;   ///< Window-only factory.
using render_loop = frame_channel<empty_packet>::loop;        ///< Window-only coordinator.
} // namespace atlas::render_host
