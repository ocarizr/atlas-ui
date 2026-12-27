/** @file @brief Windows ICU cardinal categories behind an SDK-free portable contract. */
#include <atlas/localization/catalog.hpp>
#include <cmath>
#include <icu.h>
#include <memory>

namespace atlas::localization
{
/// @brief This adapter requires the Windows 10 1903 combined ICU C API.
bool plural_backend_available() noexcept
{
    return true;
}

/// @brief Use native CLDR data and release ICU rules on every successful or failing request.
plural_result select_plural(std::string_view locale, double number) noexcept
{
    if (!std::isfinite(number))
    {
        return plural_result::failure(
            catalog_error{catalog_errc::nonfinite_count, catalog_operation::select});
    }

    const auto normalized = normalize_tag(locale);
    if (const auto* error = normalized.error_if())
    {
        return plural_result::failure(*error);
    }

    const auto& tag = *normalized.value_if();
    UErrorCode status = U_ZERO_ERROR;
    std::array<char, 128> name{};
    int32_t parsed = 0;
    (void)uloc_forLanguageTag(tag.c_str(), name.data(), static_cast<int32_t>(name.size()), &parsed,
                              &status);
    if (U_FAILURE(status) || parsed != static_cast<int32_t>(tag.size()))
    {
        return plural_result::failure(
            catalog_error{catalog_errc::invalid_subtag, catalog_operation::select});
    }

    std::unique_ptr<UPluralRules, decltype(&uplrules_close)> rules{
        uplrules_open(name.data(), &status), uplrules_close};
    if (U_FAILURE(status) || !rules)
    {
        return plural_result::failure(
            catalog_error{catalog_errc::plural_unavailable, catalog_operation::select});
    }

    std::array<UChar, 16> keyword{};
    const auto size = uplrules_select(rules.get(), number, keyword.data(),
                                      static_cast<int32_t>(keyword.size()), &status);
    if (U_FAILURE(status) || size < 0 || size >= static_cast<int32_t>(keyword.size()))
    {
        return plural_result::failure(
            catalog_error{catalog_errc::plural_failure, catalog_operation::select});
    }

    std::string value;
    for (int32_t i = 0; i < size; ++i)
    {
        value.push_back(static_cast<char>(keyword[static_cast<std::size_t>(i)]));
    }

    constexpr std::array names{"zero", "one", "two", "few", "many", "other"};
    for (std::size_t i = 0; i < names.size(); ++i)
    {
        if (value == names[i])
        {
            return plural_result::success(static_cast<plural_category>(i));
        }
    }

    return plural_result::failure(
        catalog_error{catalog_errc::plural_failure, catalog_operation::select});
}
} // namespace atlas::localization
