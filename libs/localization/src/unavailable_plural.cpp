/** @file @brief Portable build adapter with explicit unsupported native-plural diagnostics. */
#include <atlas/localization/catalog.hpp>

namespace atlas::localization
{
/// @brief Native plural data is not present in this build profile.
bool plural_backend_available() noexcept
{
    return false;
}

/// @brief Inject a supported selector rather than substituting incorrect English rules.
plural_result select_plural(std::string_view, double) noexcept
{
    return plural_result::failure(
        catalog_error{catalog_errc::plural_unavailable, catalog_operation::select});
}
} // namespace atlas::localization
