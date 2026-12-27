/** @file @brief Allocation-free thread tokens for late notification registration validation. */
#pragma once

#include <atomic>
#include <cstdint>
#include <limits>
#include <optional>

namespace atlas::jobs::detail
{
/// @brief Issue nonzero tokens without wrapping and reusing an exited origin's identity.
/// @param next Counter initialized to one and never reset while issued tokens can be observed.
inline std::optional<std::uint64_t>
reserve_thread_identity(std::atomic<std::uint64_t>& next) noexcept
{
    auto value = next.load(std::memory_order_relaxed);
    do
    {
        if (value == 0 || value == std::numeric_limits<std::uint64_t>::max())
        {
            return std::nullopt;
        }
    } while (!next.compare_exchange_weak(value, value + 1, std::memory_order_relaxed));

    return value;
}

/// @brief Return this thread's cached process-unique token; never allocate or query an OS thread
/// ID. Zero is reserved for exhaustion and never stored on an accepted task.
std::uint64_t current_thread_identity();
} // namespace atlas::jobs::detail
