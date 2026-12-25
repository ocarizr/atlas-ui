/** @file @brief Observe explicit errors without dereferencing a missing error branch. */
#pragma once
#include <atlas/result/result.hpp>
#include <optional>

namespace atlas::renderer::tests
{
/// @brief Preserve the full typed error and make unexpected success fail a comparison.
template <class T, class Error>
std::optional<Error> error_of(const result<T, Error>& outcome) noexcept
{
    if (const auto* error = outcome.error_if())
    {
        return *error;
    }

    return std::nullopt;
}
} // namespace atlas::renderer::tests
