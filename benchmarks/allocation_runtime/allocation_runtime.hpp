/** @file @brief Runtime backing for global allocation probes in Windows executables. */
#pragma once

#include <cstddef>

namespace atlas::benchmarks::allocation_runtime
{
/// @brief Delegate to the default operator. Zero alignment selects ordinary storage.
[[nodiscard]] void* allocate(std::size_t bytes, std::size_t alignment);

/// @brief Delegate to the null-returning overload with the same alignment convention.
[[nodiscard]] void* try_allocate(std::size_t bytes, std::size_t alignment) noexcept;

/// @brief Pair a block with the same runtime and alignment family that supplied it.
void release(void* pointer, std::size_t alignment) noexcept;
} // namespace atlas::benchmarks::allocation_runtime
