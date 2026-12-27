/** @file @brief Unsupported platforms report missing accessibility integration explicitly. */
#include <atlas/accessibility_host/adapter.hpp>

namespace atlas::accessibility_host
{
class adapter::impl
{
}; ///< No native endpoint on unsupported platforms.

bool available() noexcept
{
    return false;
} ///< Compile-time backend selection.

adapter::adapter(window::window&, std::shared_ptr<accessibility::channel>, diagnostics::services)
{
} ///< Never pretend support.

adapter::~adapter() = default; ///< Empty platform state.

adapter_status adapter::notify()
{
    return status_;
} ///< No native notifications.

coordinate_result adapter::coordinates() const
{
    return coordinate_result::failure(status_);
} ///< No native coordinates.
} // namespace atlas::accessibility_host
