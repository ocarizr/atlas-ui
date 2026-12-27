/** @file @brief Synchronized snapshots and an immutable native handle for presentation leases. */
#pragma once
#include "window_backend.hpp"
#include <atomic>

namespace atlas::window::detail
{
/// @brief Main retains native ownership; render consumers only read this published endpoint.
class presentation_endpoint final : public presentation_backend
{
  public:
    explicit presentation_endpoint(std::shared_ptr<presentation_backend> window)
        : window_(std::move(window)), handle_(window_->native_handle()), state_(window_->state())
    {
    } ///< Snapshot the opaque handle on the native owner thread.

    void publish(window_state state)
    {
        state_.store(state, std::memory_order_release);
    } ///< Publish after owner-thread message processing, resize or close.

    window_state state() const override
    {
        return state_.load(std::memory_order_acquire);
    } ///< Never read mutable native window fields on the render thread.

    void* native_handle() const override
    {
        return handle_;
    } ///< Read the immutable cached handle.

  private:
    std::shared_ptr<presentation_backend> window_; ///< Main must outlive render lease release.
    void* const handle_;                           ///< No SDK type crosses the public boundary.
    std::atomic<window_state> state_; ///< Publish one coherent snapshot independently of DXGI.
};
} // namespace atlas::window::detail
