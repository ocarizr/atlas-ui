/** @file @brief Bounded Unicode clipboard access owned by the editor window thread. */
#include "editor_clipboard.hpp"
#include <Windows.h>
#include <algorithm>
#include <memory>

namespace atlas::editor
{
namespace
{
constexpr std::size_t draft_limit = 256; ///< Maximum single-line editor draft size in bytes.

/// @brief Open for one synchronous operation and always release the system clipboard.
class clipboard_lock
{
  public:
    explicit clipboard_lock(HWND owner) : open_{OpenClipboard(owner) != 0}
    {
    } ///< Acquire once.

    ~clipboard_lock()
    {
        if (open_)
        {
            CloseClipboard();
        }
    } ///< Release only a successful acquisition.

    clipboard_lock(const clipboard_lock&) = delete;            ///< Acquisitions are unique.
    clipboard_lock& operator=(const clipboard_lock&) = delete; ///< Acquisitions are unique.

    explicit operator bool() const noexcept
    {
        return open_;
    } ///< Whether access was granted.

  private:
    bool open_; ///< Current owner-thread acquisition.
};

/// @brief Read only a bounded, terminated CF_UNICODETEXT payload.
std::optional<std::string> read_clipboard()
{
    const clipboard_lock access{GetActiveWindow()};
    if (!access)
    {
        return std::nullopt;
    }

    const auto memory = GetClipboardData(CF_UNICODETEXT);
    if (!memory)
    {
        return std::nullopt;
    }

    const auto unlock = [memory](const wchar_t*)
    {
        GlobalUnlock(memory);
    };
    const std::unique_ptr<const wchar_t, decltype(unlock)> data{
        static_cast<const wchar_t*>(GlobalLock(memory)), unlock};
    if (!data)
    {
        return std::nullopt;
    }

    const auto* start = data.get();
    const auto* limit = start + std::min(draft_limit + 1, GlobalSize(memory) / sizeof(wchar_t));
    const auto* end = std::find(start, limit, L'\0');
    if (end == limit)
    {
        return std::nullopt;
    }

    if (end == start)
    {
        return std::string{};
    }

    const auto length = static_cast<int>(end - start);
    const auto bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, start, length, nullptr, 0,
                                           nullptr, nullptr);
    if (bytes <= 0 || static_cast<std::size_t>(bytes) > draft_limit)
    {
        return std::nullopt;
    }

    std::string result(static_cast<std::size_t>(bytes), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, start, length, result.data(), bytes,
                            nullptr, nullptr) != bytes)
    {
        return std::nullopt;
    }

    return result;
}

/// @brief Prepare the UTF-16 clip before taking ownership of the system clipboard.
bool write_clipboard(std::string_view text)
{
    const auto window = GetActiveWindow();
    if (!window || text.empty() || text.size() > draft_limit)
    {
        return false;
    }

    const auto units = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0);
    if (units <= 0)
    {
        return false;
    }

    const auto free = [](void* memory)
    {
        GlobalFree(memory);
    };
    std::unique_ptr<void, decltype(free)> memory{
        GlobalAlloc(GMEM_MOVEABLE, (static_cast<std::size_t>(units) + 1) * sizeof(wchar_t)), free};
    if (!memory)
    {
        return false;
    }

    auto* data = static_cast<wchar_t*>(GlobalLock(memory.get()));
    if (!data)
    {
        return false;
    }

    const auto written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                             static_cast<int>(text.size()), data, units);
    data[units] = L'\0';
    GlobalUnlock(memory.get());
    if (written != units)
    {
        return false;
    }

    const clipboard_lock access{window};
    if (!access || !EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, memory.get()))
    {
        return false;
    }

    [[maybe_unused]] const auto transferred = memory.release();
    return true;
}
} // namespace

/// @brief Return owner-thread Unicode transport without exposing HWND or allocation handles.
editor_clipboard native_editor_clipboard()
{
    return {read_clipboard, write_clipboard};
}
} // namespace atlas::editor
