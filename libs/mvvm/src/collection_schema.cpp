/** @file @brief Translate collection diagnostics for existing runtime consumers. */
#include "schema_state.hpp"

namespace atlas::mvvm::detail
{
/// @brief Translate checked collection failures for existing schema callers.
[[noreturn]] void reject_collection(schema_errc code)
{
    if (code == schema_errc::item_limit)
    {
        throw std::overflow_error("MVVM collection item/value limit exhausted");
    }

    if (code == schema_errc::item_shape)
    {
        throw std::invalid_argument("invalid MVVM item key or field count");
    }

    if (code == schema_errc::item_type)
    {
        throw std::invalid_argument("MVVM item field type mismatch");
    }
    else
    {
        throw std::invalid_argument("duplicate MVVM item key");
    }
}
} // namespace atlas::mvvm::detail
