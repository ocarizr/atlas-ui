/** @file @brief Test-executable replacements; scheduler and benchmark allocations are unmodified.
 */
#include "allocation_faults.hpp"
#include "allocation_runtime.hpp"
#include <new>

#if defined(_MSC_VER)
/// @brief Preserve the CRT's compiler-specific allocation contract during static analysis.
#define ATLAS_TEST_ALLOCATION_CONTRACT _Ret_notnull_ _Post_writable_byte_size_(bytes)
#else
/// @brief Portable declaration requires no compiler-specific contract annotations.
#define ATLAS_TEST_ALLOCATION_CONTRACT
#endif

namespace
{
namespace runtime = atlas::benchmarks::allocation_runtime;

/// @brief Successful requests on the origin thread only.
thread_local std::size_t requests = 0;

/// @brief Preserve the default operator's allocation semantics through the isolated runtime.
void* allocate(std::size_t bytes)
{
    auto* result = runtime::allocate(bytes, 0);
    ++requests;
    return result;
}
} // namespace

namespace atlas::jobs::tests
{
/// @brief Read the origin-local count without allocating.
std::size_t allocation_requests() noexcept
{
    return requests;
}
} // namespace atlas::jobs::tests

/// @brief Count successful ordinary requests without intercepting failures.
ATLAS_TEST_ALLOCATION_CONTRACT
void* operator new(std::size_t bytes)
{
    return allocate(bytes);
}

/// @brief Include arrays in the same origin-local census.
ATLAS_TEST_ALLOCATION_CONTRACT
void* operator new[](std::size_t bytes)
{
    return allocate(bytes);
}

/// @brief Match ordinary runtime allocations.
void operator delete(void* pointer) noexcept
{
    runtime::release(pointer, 0);
}

/// @brief Match ordinary runtime arrays.
void operator delete[](void* pointer) noexcept
{
    runtime::release(pointer, 0);
}

/// @brief Match sized ordinary deallocation.
void operator delete(void* pointer, std::size_t) noexcept
{
    runtime::release(pointer, 0);
}

/// @brief Match sized array deallocation.
void operator delete[](void* pointer, std::size_t) noexcept
{
    runtime::release(pointer, 0);
}
