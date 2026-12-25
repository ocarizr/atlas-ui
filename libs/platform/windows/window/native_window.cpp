/** @file @brief Win32 window implementation with deferred native destruction. */
#include "win32_input.hpp"
#include "window_backend.hpp"
#include <Windows.h>
#include <new>

namespace atlas::window
{
namespace
{
/// @brief Stable WNDPROC state retained by presentation surfaces.
class native_window final : public detail::window_backend
{
  public:
    /// @brief Create a UTF-8-titled native window and establish physical client dimensions.
    window_error open(const window_options& options);

    /// @brief Release retained resources on the owner thread after outstanding work completes.
    ~native_window() override
    {
        if (handle_ != nullptr)
        {
            DestroyWindow(handle_);
        }
    }

    /// @brief Dispatch pending native messages without blocking the owner thread.
    window_state poll() override;

    input::event_batch take_input() override
    {
        return input_.buffer.drain();
    } ///< Drain values after native dispatch, never on the presentation thread.

    /// @brief Return the current physical client state on the owner thread.
    window_state state() const override
    {
        return state_;
    }

    /// @brief Resize the physical client area without changing its screen position.
    window_error resize(std::uint32_t width, std::uint32_t height) override;

    /// @brief Hide the native window and mark it closed without immediate destruction.
    void close() override
    {
        input_.buffer.try_push({input::event_kind::focus_lost});
        if (GetCapture() == handle_)
        {
            ReleaseCapture();
        }

        state_.close_requested = true;
        ShowWindow(handle_, SW_HIDE);
    }

    /// @brief Restore a window whose authoring owner rejected shutdown.
    void cancel_close() override
    {
        state_.close_requested = false;
        if (visible_)
        {
            ShowWindow(handle_, SW_SHOW);
        }
    }

    /// @brief Wait on the coordinator with a diagnostic deadline; CPU workers must not block here.
    window_error wait(std::uint32_t milliseconds) override
    {
        if (MsgWaitForMultipleObjectsEx(0, nullptr, milliseconds, QS_ALLINPUT,
                                        MWMO_INPUTAVAILABLE) == WAIT_FAILED)
        {
            return {window_errc::wait_failed, GetLastError()};
        }

        return {};
    }

    /// @brief Expose the opaque handle only inside the private native adapter boundary.
    void* native_handle() const override
    {
        return handle_;
    }

  private:
    /// @brief Update native window state without allowing exceptions across the OS callback
    /// boundary.
    static LRESULT CALLBACK procedure(HWND handle, UINT message, WPARAM wparam,
                                      LPARAM lparam) noexcept;
    HWND handle_ = nullptr; ///< Native handle, destroyed after the last surface releases it.
    window_state state_;    ///< Owner-thread snapshot.
    bool visible_{};        ///< Initial visibility restored after rejected shutdown.
    input::detail::native_input_state input_; ///< Fixed native queue independent of UI.
};

/// @brief Register the native window class and create a physical client with a validated UTF-8
/// title.
window_error native_window::open(const window_options& options)
{
    if (!input_.buffer.source())
    {
        return {window_errc::exhausted};
    }

    const int length =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, options.title.c_str(), -1, nullptr, 0);
    if (!length)
    {
        return {window_errc::invalid_title, GetLastError()};
    }

    std::unique_ptr<wchar_t[]> title{new (std::nothrow) wchar_t[static_cast<std::size_t>(length)]};
    if (!title)
    {
        return {window_errc::exhausted};
    }

    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, options.title.c_str(), -1, title.get(),
                             length))
    {
        return {window_errc::invalid_title, GetLastError()};
    }

    WNDCLASSEXW description{};
    description.cbSize = sizeof(description);
    description.lpfnWndProc = procedure;
    description.hInstance = GetModuleHandleW(nullptr);
    description.hIcon = LoadIconW(description.hInstance, MAKEINTRESOURCEW(101));
    description.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    description.lpszClassName = L"atlas_presentation_window";
    if (!RegisterClassExW(&description))
    {
        const auto code = GetLastError();
        WNDCLASSEXW existing{};
        existing.cbSize = sizeof(existing);
        if (code != ERROR_CLASS_ALREADY_EXISTS ||
            !GetClassInfoExW(description.hInstance, description.lpszClassName, &existing) ||
            existing.lpfnWndProc != procedure)
        {
            return {window_errc::registration_failed, code};
        }
    }

    RECT rectangle{0, 0, static_cast<LONG>(options.width), static_cast<LONG>(options.height)};
    if (!AdjustWindowRectExForDpi(&rectangle, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForSystem()))
    {
        return {window_errc::resize_failed, GetLastError()};
    }

    visible_ = options.visible;
    handle_ = CreateWindowExW(0, description.lpszClassName, title.get(), WS_OVERLAPPEDWINDOW,
                              CW_USEDEFAULT, CW_USEDEFAULT, rectangle.right - rectangle.left,
                              rectangle.bottom - rectangle.top, nullptr, nullptr,
                              description.hInstance, this);
    if (handle_ == nullptr)
    {
        return {window_errc::creation_failed, GetLastError()};
    }

    state_.dpi_scale = static_cast<float>(GetDpiForWindow(handle_)) / 96.0F;
    if (const auto status = resize(options.width, options.height); !status.ok())
    {
        return status;
    }

    if (visible_)
    {
        ShowWindow(handle_, SW_SHOW);
    }

    return {};
}

/// @brief Dispatch pending native messages without blocking the owner thread.
window_state native_window::poll()
{
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
    {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    return state_;
}

/// @brief Report the native operation failure before publishing a measured extent.
window_error native_window::resize(std::uint32_t width, std::uint32_t height)
{
    RECT rectangle{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    RECT client{};
    if (!AdjustWindowRectExForDpi(&rectangle, WS_OVERLAPPEDWINDOW, FALSE, 0,
                                  GetDpiForWindow(handle_)) ||
        !SetWindowPos(handle_, nullptr, 0, 0, rectangle.right - rectangle.left,
                      rectangle.bottom - rectangle.top,
                      SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) ||
        !GetClientRect(handle_, &client))
    {
        return {window_errc::resize_failed, GetLastError()};
    }

    state_.width = static_cast<std::uint32_t>(client.right - client.left);
    state_.height = static_cast<std::uint32_t>(client.bottom - client.top);
    return {};
}

/// @brief Update native window state without allowing exceptions across the OS callback boundary.
LRESULT CALLBACK native_window::procedure(HWND handle, UINT message, WPARAM wparam,
                                          LPARAM lparam) noexcept
{
    // Win32 stores the caller's pointer in a LONG_PTR slot; conversion is required by the SDK ABI.
    // NOLINTNEXTLINE(performance-no-int-to-ptr)
    auto* self = reinterpret_cast<native_window*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
    if (message == WM_NCCREATE)
    {
        // WM_NCCREATE carries CREATESTRUCTW through the integer LPARAM SDK ABI.
        // NOLINTBEGIN(performance-no-int-to-ptr)
        self =
            static_cast<native_window*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
        // NOLINTEND(performance-no-int-to-ptr)
        SetWindowLongPtrW(handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }

    if (self != nullptr)
    {
        if (input::detail::collect_input(self->input_, {handle, message, wparam, lparam}))
        {
            return 0;
        }

        if (message == WM_SIZE)
        {
            self->state_.width = LOWORD(lparam);
            self->state_.height = HIWORD(lparam);
            self->state_.minimized = wparam == SIZE_MINIMIZED;
            return 0;
        }

        if (message == WM_DPICHANGED)
        {
            self->state_.dpi_scale = static_cast<float>(HIWORD(wparam)) / 96.0F;
            // WM_DPICHANGED carries its suggested RECT through LPARAM.
            // NOLINTNEXTLINE(performance-no-int-to-ptr)
            const auto* bounds = reinterpret_cast<const RECT*>(lparam);
            SetWindowPos(handle, nullptr, bounds->left, bounds->top, bounds->right - bounds->left,
                         bounds->bottom - bounds->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }

        if (message == WM_CLOSE)
        {
            self->state_.close_requested = true;
            ShowWindow(handle, SW_HIDE);
            return 0;
        }

        if (message == WM_NCDESTROY)
        {
            SetWindowLongPtrW(handle, GWLP_USERDATA, 0);
            self->handle_ = nullptr;
        }
    }

    return DefWindowProcW(handle, message, wparam, lparam);
}
} // namespace

/// @brief Report native backend availability without allocating graphics resources.
bool backend_available() noexcept
{
    return true;
}

/// @brief Construct the compiled platform adapter or report an unavailable backend.
detail::backend_result detail::make_window_backend(const window_options& options)
{
    auto backend = std::make_shared<native_window>();
    if (const auto status = backend->open(options); !status.ok())
    {
        return backend_result::failure(status);
    }

    return backend_result::success(std::move(backend));
}
} // namespace atlas::window
