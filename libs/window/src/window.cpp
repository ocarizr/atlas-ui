/** @file @brief Window lifecycle and platform selection. */
#include "presentation_endpoint.hpp"
#include "window_backend.hpp"
#include <atlas/window/window.hpp>
#include <exception>
#include <new>

namespace atlas::window
{
namespace
{
/// @brief Apply the same limits at initial creation and every later resize.
bool valid_extent(std::uint32_t width, std::uint32_t height) noexcept
{
    return width != 0 && height != 0 && width <= 16384 && height <= 16384;
}

/// @brief Never send a coordinator into a render loop after a failed read.
window_state rejected(window_error error) noexcept
{
    return {.close_requested = true, .error = error};
}
} // namespace

/// @brief Only the immutable identity may be read before owner validation.
class window::impl
{
  public:
    const std::thread::id owner = std::this_thread::get_id(); ///< Native owner.
    std::shared_ptr<detail::window_backend> backend;          ///< Retained platform implementation.
    std::shared_ptr<detail::presentation_endpoint> endpoint;  ///< Optional cross-thread snapshot.

    void publish() const
    {
        if (endpoint)
        {
            endpoint->publish(backend->state());
        }
    } ///< Publish only from the native owner.
};

/// @brief Reject invalid configuration before allocating or mutating native resources.
window_error window_options::validate() const noexcept
{
    if (!valid_extent(width, height))
    {
        return {window_errc::invalid_extent};
    }

    if (title.empty() || title.find('\0') != std::string::npos)
    {
        return {window_errc::invalid_title};
    }

    return {};
}

/// @brief Publish a backend only once creation and initial sizing have both succeeded.
window::window(const window_options& options) : error_{options.validate()}
{
    if (!error_.ok())
    {
        return;
    }

    impl_.reset(new (std::nothrow) impl);
    if (!impl_)
    {
        error_ = {window_errc::exhausted};
        return;
    }

    auto created = detail::make_window_backend(options);
    if (const auto* error = created.error_if())
    {
        error_ = *error;
        return;
    }

    impl_->backend = std::move(*created.value_if());
}

/// @brief Release retained resources on the owner thread after outstanding work completes.
window::~window()
{
    if (!valid())
    {
        return;
    }

    if (impl_->owner != std::this_thread::get_id())
    {
        std::terminate();
    }

    if (impl_->endpoint && impl_->endpoint.use_count() != 1)
    {
        std::terminate();
    }

    impl_->backend->close();
    impl_->publish();
}

/// @brief A foreign call cannot overwrite the owner's creation outcome.
window_error window::check_owner() const noexcept
{
    if (!valid())
    {
        return error_;
    }

    return impl_->owner == std::this_thread::get_id() ? window_error{}
                                                      : window_error{window_errc::wrong_thread};
}

/// @brief Dispatch messages only on the owner thread.
window_state window::poll_events()
{
    if (const auto error = check_owner(); !error.ok())
    {
        return rejected(error);
    }

    const auto state = impl_->backend->poll();
    impl_->publish();
    return state;
}

/// @brief Rejected drains preserve all pending packets.
result<input::event_batch, window_error> window::take_input()
{
    using outcome = result<input::event_batch, window_error>; ///< Own the bounded batch inline.
    if (const auto error = check_owner(); !error.ok())
    {
        return outcome::failure(error);
    }

    const auto batch = impl_->backend->take_input();
    if (batch.status != input::input_status::ok)
    {
        const auto code = batch.status == input::input_status::wrong_thread
                              ? window_errc::wrong_thread
                              : window_errc::exhausted;
        return outcome::failure(window_error{code});
    }

    return outcome::success(batch);
}

/// @brief Refresh the presentation snapshot from native owner state.
window_state window::state() const
{
    if (const auto error = check_owner(); !error.ok())
    {
        return rejected(error);
    }

    impl_->publish();
    return impl_->backend->state();
}

/// @brief Only a valid request can change the published client extent.
window_error window::resize(std::uint32_t width, std::uint32_t height)
{
    if (const auto error = check_owner(); !error.ok())
    {
        return error;
    }

    if (!valid_extent(width, height))
    {
        return {window_errc::invalid_extent};
    }

    const auto status = impl_->backend->resize(width, height);
    impl_->publish();
    return status;
}

/// @brief Hide the window without revoking a presentation lease.
window_error window::request_close()
{
    if (const auto error = check_owner(); !error.ok())
    {
        return error;
    }

    impl_->backend->close();
    impl_->publish();
    return {};
}

/// @brief Republish an open endpoint before the render coordinator uses the restored window.
window_error window::cancel_close()
{
    if (const auto error = check_owner(); !error.ok())
    {
        return error;
    }

    impl_->backend->cancel_close();
    impl_->publish();
    return {};
}

/// @brief Only the owner may wait for native messages.
window_error window::wait_for_events(std::uint32_t timeout_ms)
{
    if (const auto error = check_owner(); !error.ok())
    {
        return error;
    }

    return impl_->backend->wait(timeout_ms);
}

/// @brief Reject invalid or foreign windows before handing out native state.
std::shared_ptr<detail::presentation_backend> detail::window_access::retain(window& value)
{
    return value.check_owner().ok() ? value.impl_->backend : nullptr;
}

/// @brief Grant an endpoint while preserving main-thread native lifetime ownership.
presentation_target window::share_presentation()
{
    if (const auto error = check_owner(); !error.ok())
    {
        return presentation_target{nullptr, error};
    }

    if (!impl_->endpoint)
    {
        impl_->endpoint = std::make_shared<detail::presentation_endpoint>(impl_->backend);
    }

    return presentation_target{impl_->endpoint};
}

/// @brief Retain immutable handle state and its synchronized snapshot channel.
presentation_target::presentation_target(std::shared_ptr<detail::presentation_backend> backend,
                                         window_error error)
    : error_(error), backend_(std::move(backend))
{
}

/// @brief A moved-from live lease has no acquisition error but no longer owns its endpoint.
window_error presentation_target::error() const noexcept
{
    return !backend_ && error_.ok() ? window_error{window_errc::empty_target} : error_;
}

/// @brief Lease reads do not dispatch native messages or call the window facade.
window_state presentation_target::state() const
{
    return backend_ ? backend_->state() : rejected(error());
}

/// @brief Retain a published endpoint without accessing the main-thread facade.
std::shared_ptr<detail::presentation_backend>
detail::window_access::retain(const presentation_target& value)
{
    return value.backend_;
}
} // namespace atlas::window
