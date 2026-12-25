/**
 * @file
 * @brief Platform-neutral native-window lifetime and physical client extents.
 */
#pragma once
#include <atlas/input/events.hpp>
#include <atlas/result/result.hpp>
#include <cstdint>
#include <memory>
#include <string>

namespace atlas::window
{
namespace detail
{
/// @brief Private bridge retaining native window lifetime without public SDK types.
class window_access;
class presentation_backend; ///< Opaque retained window/presentation endpoint.
} // namespace detail

/// @brief Window failures are reported before accessing an unavailable or foreign backend.
enum class window_errc : std::uint8_t
{
    none,                ///< Success.
    invalid_extent,      ///< Physical client dimensions must be in [1, 16384].
    invalid_title,       ///< The caption must be nonempty, valid UTF-8 without embedded nulls.
    backend_unavailable, ///< No native window adapter in this build.
    exhausted,           ///< Storage or an input identity could not be acquired.
    wrong_thread,        ///< Only the original owner may perform this action.
    empty_target,        ///< The presentation lease has moved to another owner.
    registration_failed, ///< Unable to register the native window class.
    creation_failed,     ///< Unable to open a native window.
    resize_failed,       ///< Native sizing or measurement failed.
    wait_failed          ///< The native message wait failed.
};

/// @brief Allocation-free failure detail including a platform diagnostic when available.
struct window_error
{
    window_errc code = window_errc::none; ///< Portable cause.
    std::uint32_t native_code = 0;        ///< Optional native error number.

    /// @brief True only when the operation succeeded.
    [[nodiscard]] bool ok() const noexcept
    {
        return code == window_errc::none;
    }
};

/// @brief Initial client-area configuration; dimensions are physical pixels.
struct window_options
{
    std::string title = "Atlas";                          ///< UTF-8 window title.
    std::uint32_t width = 960;                            ///< Initial client width.
    std::uint32_t height = 540;                           ///< Initial client height.
    bool visible = true;                                  ///< Show the window after creation.
    [[nodiscard]] window_error validate() const noexcept; ///< Validate before native allocation.
};

/// @brief Snapshot produced by processing native window messages.
struct window_state
{
    std::uint32_t width = 0;      ///< Current physical client width.
    std::uint32_t height = 0;     ///< Current physical client height.
    float dpi_scale = 1;          ///< Native DPI relative to 96 DPI.
    bool minimized = false;       ///< Rendering should suspend while minimized.
    bool close_requested = false; ///< Application should leave its loop.
    window_error error{};         ///< Rejected reads return a closed snapshot carrying the cause.
};

/// @brief Cross-thread presentation lease; keep its window alive and pumping until render shutdown.
class presentation_target
{
  public:
    [[nodiscard]] bool valid() const noexcept
    {
        return static_cast<bool>(backend_);
    } ///< Live lease.

    [[nodiscard]] window_error error() const noexcept; ///< Reason a lease cannot be read.
    window_state
    state() const; ///< Read a synchronized snapshot without dispatching native messages.
  private:
    explicit presentation_target(
        std::shared_ptr<detail::presentation_backend> backend,
        window_error error = {}); ///< Only the native owner can grant a lease.
    window_error error_;          ///< Retain a rejected acquisition's original cause.
    std::shared_ptr<detail::presentation_backend>
        backend_;                       ///< Immutable handle plus published window state.
    friend class window;                ///< Only the window owner can grant a presentation lease.
    friend class detail::window_access; ///< Native bridge without public SDK handles.
};

bool backend_available() noexcept; ///< Whether a native backend was compiled.

/// @brief Thread-affine window; presentation surfaces can retain its native lifetime.
class window
{
  public:
    explicit window(const window_options& options = {}); ///< Create on the calling thread.

    [[nodiscard]] bool valid() const noexcept
    {
        return error_.ok();
    } ///< Successful creation.

    [[nodiscard]] window_error error() const noexcept
    {
        return error_;
    } ///< Creation diagnostic.

    ~window(); ///< Release on the creating thread after presentation surfaces.
    /// @brief Preserve unique, thread-affine ownership; copying is forbidden.
    window(const window&) = delete;
    /// @brief Preserve unique, thread-affine ownership; copying is forbidden.
    window& operator=(const window&) = delete;
    window_state poll_events(); ///< Dispatch pending messages on the owner thread.
    [[nodiscard]] result<input::event_batch, window_error>
    take_input();               ///< Drain already-dispatched portable packets on the owner thread.
    window_state state() const; ///< Read the current native state on the owner thread.
    presentation_target
    share_presentation(); ///< Publish a lease for a dedicated graphics coordinator.
    [[nodiscard]] window_error resize(std::uint32_t width,
                                      std::uint32_t height); ///< Set a nonzero client extent.
    [[nodiscard]] window_error
    request_close(); ///< Mark closed and hide without invalidating retained surfaces.
    [[nodiscard]] window_error cancel_close(); ///< Restore the configured window visibility.
    [[nodiscard]] window_error
    wait_for_events(std::uint32_t timeout_ms = 100); ///< Sleep the coordinator, never a job worker.
  private:
    class impl;          ///< Opaque native lifetime and owner-thread state.
    window_error error_; ///< Stable creation outcome even when backend construction failed.
    [[nodiscard]] window_error
    check_owner() const noexcept; ///< Reject before touching native state.
    std::unique_ptr<impl> impl_;  ///< Owned facade implementation.
    friend class detail::window_access;
};
} // namespace atlas::window
