/**
 * @file
 * @brief Application-owned render coordination with bounded immutable frame handoff.
 */
#pragma once
#include <atlas/diagnostics/services.hpp>
#include <atlas/result/result.hpp>
#include <atlas/window/window.hpp>
#include <functional>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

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

/// @brief Bounded startup, admission and worker errors.
enum class loop_errc : std::uint8_t
{
    not_ready,             ///< Completion is still pending.
    missing_handler,       ///< The factory returned an empty pointer.
    callback_failed,       ///< An admitted operation reported failure.
    invalid_configuration, ///< Missing factory or invalid queue or deadline bounds.
    allocation_failed,     ///< The bounded queue or control storage could not be reserved.
    thread_failed,         ///< The worker could not be started.
    wrong_owner,           ///< Lifecycle control is owner-only.
    missing_pump,          ///< A pumping join requires a callback.
    deadline_exceeded      ///< A slow drain completed after the diagnostic deadline.
};

/// @brief A rejected frame never consumes its identity or a queue slot.
enum class frame_admission : std::uint8_t
{
    accepted,    ///< Snapshot committed to the FIFO.
    unavailable, ///< Startup failed.
    closed,      ///< Admission ended.
    wrong_owner, ///< Only the coordinator thread can publish.
    invalid_id,  ///< IDs must be positive and increasing.
    full         ///< Retry after the consumer frees a slot.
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
/// @brief Erase only callbacks with a nonthrowing invocation contract.
template <class Result> class callback
{
  public:
    callback() = default; ///< Empty callback for validation and release.

    /// @brief Retain the callable through its last worker use.
    template <class F>
        requires(!std::is_same_v<std::remove_cvref_t<F>, callback> &&
                 std::is_nothrow_invocable_r_v<Result, F&>)
    callback(F&& call) : call_{std::forward<F>(call)}
    {
    }

    explicit operator bool() const noexcept
    {
        return bool(call_);
    } ///< Check before use.

    Result operator()() const noexcept
    {
        return call_();
    } ///< Invoke a validated callback.

  private:
    std::function<Result()> call_; ///< Owned callback with checked signature.
};

/// @brief Shared thread lifecycle and ring indices. Only a matching channel can start or feed it.
class coordinator
{
    template <class> friend struct render_host::frame_channel;

    /// @brief Worker operations on typed storage. No packet crosses this interface.
    struct transport
    {
        virtual bool initialize() noexcept = 0; ///< Construct the handler on the worker.
        virtual std::uint64_t
        take(std::size_t index) noexcept = 0; ///< Take and identify one frame.
        virtual bool
        render() noexcept = 0; ///< Consume and release the current frame outside the lock.
        virtual bool drain() noexcept = 0;    ///< Finish graphics work on the worker.
        virtual bool shutdown() noexcept = 0; ///< Final cleanup even after a failed drain.
        virtual void clear() noexcept = 0; ///< Destroy handler and abandoned packets before done.
      protected:
        ~transport() = default; ///< Owned directly by the typed loop.
    };

    coordinator(bool factory, loop_options options,
                diagnostics::services destinations); ///< Validate before allocating slots.
    ~coordinator(); ///< Join before the typed storage can be destroyed.
    bool start(transport& frames,
               bool allocated) noexcept; ///< Called after bounded slot allocation.
    frame_admission try_admit(
        std::uint64_t id,
        const std::function<void(std::size_t)>& store) noexcept; ///< Commit one slot under lock.
    bool request_stop() noexcept;                                ///< Close admission.
    bool finished() const noexcept;                              ///< Observe worker cleanup.
    loop_result outcome() const noexcept; ///< Acquire a published outcome without blocking.
    loop_result
    try_stop_and_join(const detail::callback<void>& pump) noexcept; ///< Drain and report.
    loop_statistics statistics() const noexcept;                    ///< Snapshot counters.

    loop_errc startup_ = loop_errc::not_ready; ///< Refusal before worker creation.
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
        virtual bool
        render(const snapshot& frame) noexcept = 0; ///< Consume one immutable snapshot.

        virtual bool drain() noexcept
        {
            return true;
        } ///< Wait for GPU work after the last frame, including after render failure.

        virtual bool shutdown() noexcept
        {
            return true;
        } ///< Final checks and cleanup even if drain failed. Never assume GPU completion here.
    };

    using factory = detail::callback<std::unique_ptr<handler>>; ///< Runs on the render thread.

    /// @brief Main-owned bounded FIFO with one persistent render thread.
    class loop
    {
      public:
        explicit loop(factory create, loop_options options = {},
                      diagnostics::services destinations = {})
            : frames_(std::move(create)),
              control_(bool(frames_.create), options, std::move(destinations))
        {
            if (!control_.finished())
            {
                frames_.queue.reset(new (std::nothrow) snapshot[options.capacity]);
                if (!control_.start(frames_, bool(frames_.queue)))
                {
                    frames_.clear();
                }
            }
            else
            {
                frames_.clear();
            }
        } ///< Validate limits and allocate all slots before starting the worker.

        loop(const loop&) = delete;            ///< One main-thread lifecycle owner.
        loop& operator=(const loop&) = delete; ///< Storage must stay at a stable address.

        bool try_submit(snapshot frame) noexcept
        {
            return try_admit(std::move(frame)) == frame_admission::accepted;
        } ///< Simple accept/reject for callers retrying normal backpressure.

        [[nodiscard]] frame_admission try_admit(snapshot frame) noexcept
        {
            auto store = [&](std::size_t index) noexcept
            {
                frames_.queue[index] = std::move(frame);
            };
            return control_.try_admit(frame.id, std::ref(store));
        } ///< Store synchronously without allocating or retaining a callback on rejection.

        bool request_stop() noexcept
        {
            return control_.request_stop();
        } ///< Close admission and drain accepted frames.

        bool finished() const noexcept
        {
            return control_.finished();
        } ///< Published after worker cleanup.

        [[nodiscard]] loop_result outcome() const noexcept
        {
            return control_.outcome();
        } ///< Obtain the first failure or success after cleanup, or not_ready before publication.

        [[nodiscard]] loop_result try_stop_and_join(const detail::callback<void>& pump) noexcept
        {
            return control_.try_stop_and_join(pump);
        } ///< Owner-only pumping join. Worker failures are returned after cleanup.

        loop_statistics statistics() const noexcept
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

            bool initialize() noexcept override
            {
                consumer = create();
                return bool(consumer);
            } ///< Retain factory captures through handler destruction.

            std::uint64_t take(std::size_t index) noexcept override
            {
                current = std::move(queue[index]);
                return current.id;
            } ///< Free the slot before rendering.

            bool render() noexcept override
            {
                const auto frame = std::move(current);
                return consumer->render(frame);
            } ///< Release the packet before publishing completion.

            bool drain() noexcept override
            {
                return consumer->drain();
            } ///< Drain thread-affine work.

            bool shutdown() noexcept override
            {
                return consumer->shutdown();
            } ///< Finalize before handler destruction.

            void clear() noexcept override
            {
                consumer.reset();
                queue.reset();
                create = {};
            } ///< Called only after admission closes, outside all queue locks.

            factory create;                    ///< Invoked once.
            std::unique_ptr<handler> consumer; ///< Worker owned.
            std::unique_ptr<snapshot[]> queue; ///< Access slots only under the queue lock.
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
