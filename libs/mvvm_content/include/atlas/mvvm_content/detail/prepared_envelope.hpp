/**
 * @file
 * @brief Legacy vector-returning envelope adapter used by UI codecs.
 */
#pragma once
#include <atlas/mvvm_content/detail/prepared_wire.hpp>
#include <stdexcept>

namespace atlas::mvvm_content::detail
{
/// @brief Preserve legacy writer failure categories.
template <class Error>
std::vector<std::byte> require_sealed(result<std::vector<std::byte>, Error> sealed)
{
    if (!sealed.has_value())
    {
        throw std::length_error("Prepared content exceeds its byte budget");
    }

    return std::move(*sealed.value_if());
}

/// @brief Preserve the vector-returning encoder contract for established callers.
inline std::vector<std::byte> seal_prepared(binary<false>& payload, signature magic,
                                            std::uint16_t version)
{
    return require_sealed(try_seal_prepared(payload, magic, version));
}
} // namespace atlas::mvvm_content::detail
