/** @file @brief Verify submission and synchronization separately with the original error code. */
#pragma once
#include <atlas/renderer/passes.hpp>
#include <gtest/gtest.h>

namespace atlas::renderer::tests
{
/// @brief A rejected submission must never be followed by a fence wait.
inline ::testing::AssertionResult
completed(resource_store& store, const result<completion_token, recording_errc>& submitted)
{
    if (const auto* error = submitted.error_if())
    {
        return ::testing::AssertionFailure()
               << "recording failed with code " << static_cast<unsigned>(*error);
    }

    const auto waited = store.try_wait(*submitted.value_if());
    if (const auto* error = waited.error_if())
    {
        return ::testing::AssertionFailure()
               << "GPU wait failed with code " << static_cast<unsigned>(*error);
    }

    return ::testing::AssertionSuccess();
}
} // namespace atlas::renderer::tests
