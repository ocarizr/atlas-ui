/** @file @brief Origin-thread-only allocation failures confined to the storage-failure executable.
 */
#pragma once
#include <cstddef>

namespace atlas::jobs::tests
{
/// @brief Ordinary allocation attempts on this thread, excluding other workers and DLL paths.
std::size_t allocation_requests() noexcept;

/// @brief Fail one ordinary allocation after the selected number succeeds on this thread.
class allocation_fault
{
  public:
    explicit allocation_fault(
        std::size_t successful_requests); ///< Arm a single origin-thread failure.
    ~allocation_fault(); ///< Disarm before assertions or the next independent scenario.
    allocation_fault(const allocation_fault&) = delete; ///< Fault scopes cannot be copied.
    allocation_fault&
    operator=(const allocation_fault&) = delete; ///< Fault scopes cannot be assigned.
};
} // namespace atlas::jobs::tests
