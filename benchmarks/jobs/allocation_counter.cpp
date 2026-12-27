/**
 * @file
 * @brief Replacement C++ allocation-request census used only by the workload benchmark.
 */

#include "allocation_counter.hpp"

#include "allocation_runtime.hpp"

#include <atomic>
#include <new>

// Preserve the CRT's declared contracts when MSVC /analyze checks replacements.
#if defined(_MSC_VER)
/// @brief Compiler-specific allocation-contract annotation for the benchmark replacement operators.
#define ATLAS_BENCHMARK_ALLOCATION_CONTRACT _Ret_notnull_ _Post_writable_byte_size_(bytes)
/// @brief Compiler-specific allocation-contract annotation for the benchmark replacement operators.
#define ATLAS_BENCHMARK_NOTHROW_CONTRACT                                                           \
    _Ret_maybenull_ _Success_(return != 0) _Post_writable_byte_size_(bytes)
#else
/// @brief Compiler-specific allocation-contract annotation for the benchmark replacement operators.
#define ATLAS_BENCHMARK_ALLOCATION_CONTRACT
/// @brief Compiler-specific allocation-contract annotation for the benchmark replacement operators.
#define ATLAS_BENCHMARK_NOTHROW_CONTRACT
#endif

namespace runtime = atlas::benchmarks::allocation_runtime;

// Replacement allocators are confined to the benchmark executable, never jobs.
namespace
{
/// @brief Whether the explicitly started benchmark allocation census is active.
std::atomic<bool> enabled{false};
/// @brief Successful allocation requests observed in the current census window.
std::atomic<std::uint64_t> calls{0};
/// @brief Requested allocation bytes observed in the current census window.
std::atomic<std::uint64_t> requested{0};

/// @brief Store a bounded diagnostic observation while preserving loss/error accounting.
void record(std::size_t bytes) noexcept
{
    if (enabled.load(std::memory_order_relaxed))
    {
        calls.fetch_add(1, std::memory_order_relaxed);
        requested.fetch_add(bytes, std::memory_order_relaxed);
    }
}

/// @brief Count successful requests without observing any runtime padding.
void* counted(void* pointer, std::size_t bytes) noexcept
{
    if (pointer)
    {
        record(bytes);
    }

    return pointer;
}
} // namespace

namespace atlas::jobs::workloads
{
/// @brief Reset and enable the benchmark's successful C++ allocation-request census.
void begin_allocation_counting() noexcept
{
    calls.store(0);
    requested.store(0);
    enabled.store(true);
}

/// @brief Disable allocation counting and return requests/bytes observed in the census window.
allocation_counts end_allocation_counting() noexcept
{
    enabled.store(false);
    return {calls.load(), requested.load()};
}

} // namespace atlas::jobs::workloads

/// @brief Allocate storage and count only successful allocation requests; nothrow overloads return
/// null on failure.
ATLAS_BENCHMARK_ALLOCATION_CONTRACT
void* operator new(std::size_t bytes)
{
    return counted(runtime::allocate(bytes, 0), bytes);
}

/// @brief Allocate storage and count only successful allocation requests; nothrow overloads return
/// null on failure.
ATLAS_BENCHMARK_ALLOCATION_CONTRACT
void* operator new[](std::size_t bytes)
{
    return counted(runtime::allocate(bytes, 0), bytes);
}

/// @brief Release the matching allocation without counting deallocation as an allocation request.
void operator delete(void* pointer) noexcept
{
    runtime::release(pointer, 0);
}

/// @brief Release the matching allocation without counting deallocation as an allocation request.
void operator delete[](void* pointer) noexcept
{
    runtime::release(pointer, 0);
}

/// @brief Release the matching allocation without counting deallocation as an allocation request.
void operator delete(void* pointer, std::size_t) noexcept
{
    runtime::release(pointer, 0);
}

/// @brief Release the matching allocation without counting deallocation as an allocation request.
void operator delete[](void* pointer, std::size_t) noexcept
{
    runtime::release(pointer, 0);
}

/// @brief Allocate aligned storage and count only successful allocation requests; nothrow overloads
/// return null on failure.
ATLAS_BENCHMARK_ALLOCATION_CONTRACT
void* operator new(std::size_t bytes, std::align_val_t alignment)
{
    return counted(runtime::allocate(bytes, static_cast<std::size_t>(alignment)), bytes);
}

/// @brief Allocate aligned storage and count only successful allocation requests; nothrow overloads
/// return null on failure.
ATLAS_BENCHMARK_ALLOCATION_CONTRACT
void* operator new[](std::size_t bytes, std::align_val_t alignment)
{
    return counted(runtime::allocate(bytes, static_cast<std::size_t>(alignment)), bytes);
}

/// @brief Release the matching aligned allocation without counting deallocation as an allocation
/// request.
void operator delete(void* pointer, std::align_val_t alignment) noexcept
{
    runtime::release(pointer, static_cast<std::size_t>(alignment));
}

/// @brief Release the matching aligned allocation without counting deallocation as an allocation
/// request.
void operator delete[](void* pointer, std::align_val_t alignment) noexcept
{
    runtime::release(pointer, static_cast<std::size_t>(alignment));
}

/// @brief Release the matching aligned allocation without counting deallocation as an allocation
/// request.
void operator delete(void* pointer, std::size_t, std::align_val_t alignment) noexcept
{
    runtime::release(pointer, static_cast<std::size_t>(alignment));
}

/// @brief Release the matching aligned allocation without counting deallocation as an allocation
/// request.
void operator delete[](void* pointer, std::size_t, std::align_val_t alignment) noexcept
{
    runtime::release(pointer, static_cast<std::size_t>(alignment));
}

/// @brief Allocate storage and count only successful allocation requests; nothrow overloads return
/// null on failure.
ATLAS_BENCHMARK_NOTHROW_CONTRACT
void* operator new(std::size_t bytes, const std::nothrow_t&) noexcept
{
    return counted(runtime::try_allocate(bytes, 0), bytes);
}

/// @brief Allocate storage and count only successful allocation requests; nothrow overloads return
/// null on failure.
ATLAS_BENCHMARK_NOTHROW_CONTRACT
void* operator new[](std::size_t bytes, const std::nothrow_t&) noexcept
{
    return counted(runtime::try_allocate(bytes, 0), bytes);
}

/// @brief Release the matching allocation without counting deallocation as an allocation request.
void operator delete(void* pointer, const std::nothrow_t&) noexcept
{
    runtime::release(pointer, 0);
}

/// @brief Release the matching allocation without counting deallocation as an allocation request.
void operator delete[](void* pointer, const std::nothrow_t&) noexcept
{
    runtime::release(pointer, 0);
}

/// @brief Allocate aligned storage and count only successful allocation requests; nothrow overloads
/// return null on failure.
ATLAS_BENCHMARK_NOTHROW_CONTRACT
void* operator new(std::size_t bytes, std::align_val_t alignment, const std::nothrow_t&) noexcept
{
    return counted(runtime::try_allocate(bytes, static_cast<std::size_t>(alignment)), bytes);
}

/// @brief Allocate aligned storage and count only successful allocation requests; nothrow overloads
/// return null on failure.
ATLAS_BENCHMARK_NOTHROW_CONTRACT
void* operator new[](std::size_t bytes, std::align_val_t alignment, const std::nothrow_t&) noexcept
{
    return counted(runtime::try_allocate(bytes, static_cast<std::size_t>(alignment)), bytes);
}

/// @brief Release the matching aligned allocation without counting deallocation as an allocation
/// request.
void operator delete(void* pointer, std::align_val_t alignment, const std::nothrow_t&) noexcept
{
    runtime::release(pointer, static_cast<std::size_t>(alignment));
}

/// @brief Release the matching aligned allocation without counting deallocation as an allocation
/// request.
void operator delete[](void* pointer, std::align_val_t alignment, const std::nothrow_t&) noexcept
{
    runtime::release(pointer, static_cast<std::size_t>(alignment));
}
