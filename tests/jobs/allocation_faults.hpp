/** @file @brief Count ordinary test allocations on the origin thread. */
#pragma once
#include <cstddef>

namespace atlas::jobs::tests
{
/// @brief Successful ordinary allocation requests on the calling thread.
std::size_t allocation_requests() noexcept;
} // namespace atlas::jobs::tests
