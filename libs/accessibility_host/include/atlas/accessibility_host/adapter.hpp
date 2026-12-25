/**
 * @file
 * @brief Platform-selected accessibility endpoint attached to an application window.
 */
#pragma once
#include <atlas/accessibility/channel.hpp>
#include <atlas/window/window.hpp>
#include <cstdint>

namespace atlas::accessibility_host
{
/// @brief Physical client origin and logical-unit scale, captured only by the native owner.
struct screen_transform
{
    double x = 0;     ///< Physical screen client origin.
    double y = 0;     ///< Physical screen client origin.
    double scale = 1; ///< Physical pixels per logical unit.
};

bool available() noexcept; ///< Whether a supported native adapter was compiled.

/// @brief Attachment and owner-operation outcomes.
enum class adapter_status : std::uint8_t
{
    ready,              ///< The owner can publish changes.
    unavailable,        ///< No usable native window.
    missing_channel,    ///< Attachment requires a publication source.
    wrong_thread,       ///< An owner operation was attempted from a different thread.
    attachment_failed,  ///< The native provider could not be installed.
    notification_failed ///< A native payload could not be prepared.
};

/// @brief Owner coordinates or the reason they cannot be used.
using coordinate_result = result<screen_transform, adapter_status>;

/// @brief Window owner attachment; destroy before its borrowed window and close its channel first.
class adapter
{
  public:
    adapter(window::window& window, std::shared_ptr<accessibility::channel> source,
            diagnostics::services sinks = {}); ///< Attach without exposing SDK types.
    ~adapter();                       ///< Disconnect all retained providers on the creating thread.
    adapter(const adapter&) = delete; ///< One native attachment.
    adapter& operator=(const adapter&) = delete; ///< One native attachment.

    /// @brief Inspect attachment without issuing any native calls.
    [[nodiscard]] adapter_status status() const noexcept
    {
        return status_;
    }

    [[nodiscard]] adapter_status
    notify(); ///< After semantic publication, raise committed-state change events.
    [[nodiscard]] coordinate_result
    coordinates() const; ///< Refresh after window movement/DPI changes.
  private:
    adapter_status status_ = adapter_status::unavailable; ///< Attachment result.
    class impl;                                           ///< Selected platform implementation.
    std::unique_ptr<impl> impl_;                          ///< Native resources remain private.
};
} // namespace atlas::accessibility_host
