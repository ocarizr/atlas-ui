/** @file @brief Exercise only the installed, exception-free validation interface. */
#include <atlas/localization/validation.hpp>

#if defined(_CPPUNWIND) || defined(__EXCEPTIONS) || defined(__cpp_exceptions) ||                   \
    defined(_CPPRTTI) || defined(__GXX_RTTI)
#error Expected disabled exceptions and RTTI
#endif
#ifdef __clang__
#if __has_feature(cxx_exceptions) || __has_feature(cxx_rtti)
#error Expected disabled Clang exceptions and RTTI
#endif
#endif
#ifdef _MSVC_LANG
static_assert(_MSVC_LANG == 202002L && !_HAS_EXCEPTIONS);
#else
static_assert(__cplusplus == 202002L);
#endif

/// @brief Verify both branches at runtime without assertions that disappear in Release.
int main()
{
    using namespace atlas::localization;
    definition data{"en", {language{}}};
    auto& table = data.languages.front();
    table.tag = "EN";
    table.messages.push_back(message{"title", "text"});
    validation_slot scratch[1]{};
    if (!validate_catalog(data, scratch).has_value())
    {
        return 1;
    }

    table.messages.front().text = "x\xff";
    const auto checked = validate_catalog(data, scratch);
    const auto* error = checked.error_if();
    return error && error->code == catalog_errc::invalid_utf8 &&
                   error->operation == catalog_operation::literal && error->byte_offset == 1 &&
                   error->language_index == 0 && error->message_index == 0 && table.tag == "EN"
               ? 0
               : 2;
}
