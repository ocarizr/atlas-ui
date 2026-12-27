/** @file @brief Explicit SDK-free backend rejection. */
#include "window_backend.hpp"

namespace atlas::window
{
/// @brief Report native backend availability without allocating graphics resources.
bool backend_available() noexcept
{
    return false;
}

/// @brief Construct the compiled platform adapter or report an unavailable backend.
detail::backend_result detail::make_window_backend(const window_options&)
{
    return backend_result::failure(window_error{window_errc::backend_unavailable});
}
} // namespace atlas::window
