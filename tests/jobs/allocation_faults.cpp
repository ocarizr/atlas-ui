/** @file @brief Test-executable replacements; scheduler and benchmark allocations are unmodified.
 */
#include "allocation_faults.hpp"
#include <algorithm>
#include <cstdlib>
#include <limits>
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
/// @brief No global cross-thread failure state; workers and unrelated test infrastructure keep
/// running.
thread_local std::size_t remaining = std::numeric_limits<std::size_t>::max();
/// @brief Origin-local attempts observed without changing allocation behavior.
thread_local std::size_t requests = 0;

/// @brief Inject once, then restore allocation before throwing so cleanup can allocate safely.
void* allocate(std::size_t bytes)
{
    ++requests;
    if (remaining != std::numeric_limits<std::size_t>::max())
    {
        if (!remaining)
        {
            remaining = std::numeric_limits<std::size_t>::max();
            throw std::bad_alloc{};
        }

        --remaining;
    }

    if (auto* result = std::malloc(std::max<std::size_t>(bytes, 1)))
    {
        return result;
    }

    throw std::bad_alloc{};
}
} // namespace

namespace atlas::jobs::tests
{
/// @brief Read a nonallocating origin-local counter outside fault scopes.
std::size_t allocation_requests() noexcept
{
    return requests;
}

/// @brief Arm only this test's producer thread.
allocation_fault::allocation_fault(std::size_t successful_requests)
{
    remaining = successful_requests;
}

/// @brief Never leave a fault armed across assertions, early exits or another test.
allocation_fault::~allocation_fault()
{
    remaining = std::numeric_limits<std::size_t>::max();
}
} // namespace atlas::jobs::tests

/// @brief Ordinary allocations in this executable can be failed by an origin-thread scope.
ATLAS_TEST_ALLOCATION_CONTRACT
void* operator new(std::size_t bytes)
{
    return allocate(bytes);
}

/// @brief Arrays share the same single-failure policy.
ATLAS_TEST_ALLOCATION_CONTRACT
void* operator new[](std::size_t bytes)
{
    return allocate(bytes);
}

/// @brief Match ordinary malloc-backed test allocations.
void operator delete(void* pointer) noexcept
{
    std::free(pointer);
}

/// @brief Match ordinary malloc-backed test arrays.
void operator delete[](void* pointer) noexcept
{
    std::free(pointer);
}

/// @brief Match sized ordinary deallocation.
void operator delete(void* pointer, std::size_t) noexcept
{
    std::free(pointer);
}

/// @brief Match sized array deallocation.
void operator delete[](void* pointer, std::size_t) noexcept
{
    std::free(pointer);
}
