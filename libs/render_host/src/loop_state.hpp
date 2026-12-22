/** @file @brief Bounded handoff state retained until coordinator destruction completes. */
#pragma once
#include <atlas/render_host/render_loop.hpp>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace atlas::render_host::detail
{
/// @brief Main owns admission/lifecycle; worker owns handler/graphics, sharing only queue metadata.
class coordinator::impl
{
  public:
    /// @brief Retain validated limits and diagnostics for the worker.
    impl(loop_options policy, diagnostics::services services)
        : options(policy), destinations(std::move(services))
    {
    }

    void check_owner() const
    {
        if (owner != std::this_thread::get_id())
        {
            throw std::logic_error("render loop requires its main owner");
        }
    } ///< Reject lifecycle/admission from render workers.

    void
    run(transport& frames) noexcept; ///< Contain failures and publish completion after cleanup.
    bool invoke(transport& frames, loop_phase phase); ///< Isolate each worker phase.
    loop_options options;               ///< Validated immutable capacities and diagnostic deadline.
    diagnostics::services destinations; ///< Retained thread-safe optional diagnostics endpoints.
    const std::thread::id owner =
        std::this_thread::get_id(); ///< Composition root lifecycle thread.
    mutable std::mutex mutex;       ///< Queue metadata guard, never held across handlers.
    std::condition_variable
        wake;             ///< Sleep an idle dedicated coordinator without consuming CPU workers.
    std::size_t head = 0; ///< Next FIFO read position.
    std::size_t tail = 0; ///< Next FIFO write position.
    std::uint64_t last_id = 0;     ///< Last accepted identity, unaffected by backpressure.
    loop_statistics counts;        ///< Protected observational counters.
    bool stopping = false;         ///< Admission closed, accepted frames still drain.
    loop_error error;              ///< Worker writes before publishing done.
    std::exception_ptr failure;    ///< Original exception retained for the legacy join.
    std::atomic<bool> done{false}; ///< Release publication after handler destruction.
    std::jthread thread;           ///< Destroyed/joined before shared execution state.
};
} // namespace atlas::render_host::detail
