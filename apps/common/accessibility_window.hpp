/** @file @brief Composition-root lifetime for one window's reusable assistive endpoint. */
#pragma once
#include <atlas/accessibility_host/adapter.hpp>
#include <atlas/application/runtime_literal.hpp>
#include <atlas/diagnostics/services.hpp>
#include <atlas/ui/accessibility_frame.hpp>
#include <memory>
#include <utility>

namespace atlas::application
{
/// @brief Close requests before disconnecting providers and releasing the borrowed native window.
class accessibility_window
{
  public:
    accessibility_window(window::window& target, diagnostics::services sinks)
        : sinks_{std::move(sinks)}, source_{std::make_shared<accessibility::channel>(sinks_)}
    {
        ui::accessibility_frame{*source_}.publish();
        if (accessibility_host::available())
        {
            host_ = std::make_unique<accessibility_host::adapter>(target, source_, sinks_);
            if (host_->status() != accessibility_host::adapter_status::ready)
            {
                diagnostics::write(sinks_, diagnostics::log_level::error,
                                   "application.accessibility",
                                   ATLAS_RUNTIME_LITERAL("Accessibility attachment failed"));
                host_.reset();
            }
        }
    } ///< Native selection remains in accessibility_host, never in application public APIs.

    ~accessibility_window()
    {
        if (!source_->close().has_value())
        {
            diagnostics::write(sinks_, diagnostics::log_level::error, "application.accessibility",
                               ATLAS_RUNTIME_LITERAL("Window released outside the channel owner"));
        }
    } ///< Pending native requests never survive shutdown.

    accessibility_window(const accessibility_window&) = delete; ///< One owner/window attachment.
    accessibility_window&
    operator=(const accessibility_window&) = delete; ///< Never alias lifecycle.

    std::shared_ptr<accessibility::channel> source() const
    {
        return source_;
    } ///< Shared safe ingress.

    ui::accessibility_view coordinates(bool logical_units = true) const
    {
        if (!host_)
        {
            return {};
        }

        const auto value = host_->coordinates();
        if (const auto* screen = value.value_if())
        {
            return {screen->x, screen->y, logical_units ? screen->scale : 1};
        }

        diagnostics::write(sinks_, diagnostics::log_level::error, "application.accessibility",
                           ATLAS_RUNTIME_LITERAL("Accessibility coordinates unavailable"));
        return {};
    } ///< Refresh screen origin every frame, including movement without resizing.

    void notify()
    {
        if (host_ && host_->notify() != accessibility_host::adapter_status::ready)
        {
            diagnostics::write(sinks_, diagnostics::log_level::error, "application.accessibility",
                               ATLAS_RUNTIME_LITERAL("Accessibility notification failed"));
        }
    } ///< Only after successful owner publication.
  private:
    diagnostics::services sinks_;                    ///< Report owner violations during teardown.
    std::shared_ptr<accessibility::channel> source_; ///< Provider ingress; closed on scope exit.
    std::unique_ptr<accessibility_host::adapter> host_; ///< Retires before the native window.
};
} // namespace atlas::application
