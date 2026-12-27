/** @file @brief Private window-to-platform adapter. */
#pragma once
#include <atlas/window/window.hpp>
#include <thread>

namespace atlas::window::detail
{
/// @brief Only snapshot access and the native presentation handle cross the renderer boundary.
class presentation_backend
{
  public:
    virtual ~presentation_backend() = default; ///< Release after owner-coordinated teardown.
    virtual window_state state() const = 0;    ///< Query physical client state.
    virtual void* native_handle() const = 0;   ///< Backend-only native handle.
};

/// @brief Native control belongs exclusively to the window owner.
class window_backend : public presentation_backend
{
  public:
    virtual window_state poll() = 0;             ///< Dispatch messages.
    virtual input::event_batch take_input() = 0; ///< Drain native input.
    virtual window_error resize(std::uint32_t width,
                                std::uint32_t height) = 0;     ///< Resize client area.
    virtual void close() = 0;                                  ///< Hide and mark closed.
    virtual void cancel_close() = 0;                           ///< Cancel a pending close.
    virtual window_error wait(std::uint32_t milliseconds) = 0; ///< Wait for messages.
};

using backend_result =
    result<std::shared_ptr<window_backend>, window_error>;         ///< Native ownership or failure.
backend_result make_window_backend(const window_options& options); ///< Select compiled backend.

/// @brief Private bridge used by the presentation backend.
class window_access
{
  public:
    static std::shared_ptr<presentation_backend>
    retain(window& value); ///< Check owner and retain lifetime.
    static std::shared_ptr<presentation_backend>
    retain(const presentation_target& value); ///< Retain a published cross-thread endpoint.
};
} // namespace atlas::window::detail
