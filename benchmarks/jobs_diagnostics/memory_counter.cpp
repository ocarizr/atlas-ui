/** @file @brief Dedicated-executable replacement new/delete with generation-tagged ownership. */
#include "memory_counter.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>

namespace
{
/// @brief Fixed observer storage never allocates recursively while intercepting new.
struct census
{
    std::atomic<std::size_t> calls{0}, requested{0}, live{0}, peak{0}; ///< Independent counters.
};

/// @brief Alignment and original malloc pointer are private to this diagnostic executable.
struct alignas(std::max_align_t) allocation_header
{
    void* allocation;       ///< Original block returned by malloc, before alignment/header padding.
    std::size_t bytes;      ///< Caller-requested bytes; zero-sized allocations still own a block.
    std::size_t generation; ///< Zero excludes an allocation from all census generations.
};

constinit std::array<census, 64>
    generations{}; ///< Bounded observers, separate from measured bytes.
constinit std::atomic<std::size_t> next_generation{0}, active_generation{0}; ///< No timing hooks.

/// @brief Preserve requested alignment and attach metadata only in the isolated memory probe.
void* allocate(std::size_t bytes, std::size_t alignment)
{
    alignment = std::max(alignment, alignof(allocation_header));
    constexpr auto maximum = std::numeric_limits<std::size_t>::max();
    const auto payload = std::max(bytes, std::size_t{1});
    if ((alignment & (alignment - 1)) != 0 || payload > maximum - sizeof(allocation_header) ||
        alignment - 1 > maximum - sizeof(allocation_header) - payload)
    {
        throw std::bad_alloc{};
    }

    auto* allocation = std::malloc(payload + sizeof(allocation_header) + alignment - 1);
    if (!allocation)
    {
        throw std::bad_alloc{};
    }

    void* payload_start = static_cast<std::byte*>(allocation) + sizeof(allocation_header);
    auto space = payload + alignment - 1;
    auto* aligned = static_cast<std::byte*>(std::align(alignment, payload, payload_start, space));
    if (!aligned)
    {
        std::free(allocation);
        throw std::bad_alloc{};
    }

    auto* header = reinterpret_cast<allocation_header*>(aligned - sizeof(allocation_header));
    const auto generation = active_generation.load(std::memory_order_relaxed);
    *header = {allocation, bytes, generation};
    if (generation)
    {
        auto& state = generations[generation];
        state.calls.fetch_add(1, std::memory_order_relaxed);
        state.requested.fetch_add(bytes, std::memory_order_relaxed);
        const auto live = state.live.fetch_add(bytes, std::memory_order_relaxed) + bytes;
        auto peak = state.peak.load(std::memory_order_relaxed);
        while (peak < live &&
               !state.peak.compare_exchange_weak(peak, live, std::memory_order_relaxed))
        {
        }
    }

    return aligned;
}

/// @brief Return ownership even after capture pauses or another generation starts.
void deallocate(void* pointer) noexcept
{
    if (!pointer)
    {
        return;
    }

    auto* header = reinterpret_cast<allocation_header*>(static_cast<std::byte*>(pointer) -
                                                        sizeof(allocation_header));
    if (header->generation)
    {
        generations[header->generation].live.fetch_sub(header->bytes, std::memory_order_relaxed);
    }

    std::free(header->allocation);
}
} // namespace

namespace atlas::jobs_diagnostics::benchmarks
{
/// @brief Keep generations distinct so late frees cannot debit a later recovery wave.
std::size_t begin_memory_census()
{
    const auto generation = next_generation.fetch_add(1, std::memory_order_relaxed) + 1;
    if (generation >= generations.size())
    {
        throw std::runtime_error{"Memory census generation capacity exhausted"};
    }

    active_generation.store(generation, std::memory_order_relaxed);
    return generation;
}

/// @brief Pausing only disables new ownership tags; existing headers keep their generation.
void pause_memory_census() noexcept
{
    active_generation.store(0, std::memory_order_relaxed);
}

/// @brief Independent atomic observations become stable after the owning work has joined.
memory_snapshot read_memory_census(std::size_t generation)
{
    if (!generation || generation >= generations.size())
    {
        throw std::invalid_argument{"Invalid memory census generation"};
    }

    const auto& state = generations[generation];
    return {state.calls.load(), state.requested.load(), state.live.load(), state.peak.load()};
}

/// @brief The observer's private prefix is excluded from requested scheduler bytes.
std::size_t memory_observer_header_bytes() noexcept
{
    return sizeof(allocation_header);
}
} // namespace atlas::jobs_diagnostics::benchmarks

#if defined(_MSC_VER)
/// @brief Keep the replacement allocation declarations compatible with the CRT contract.
#define ATLAS_MEMORY_CENSUS_CONTRACT _Ret_notnull_ _Post_writable_byte_size_(bytes)
#else
/// @brief Other toolchains need no native annotation on replacement allocation.
#define ATLAS_MEMORY_CENSUS_CONTRACT
#endif

ATLAS_MEMORY_CENSUS_CONTRACT
void* operator new(std::size_t bytes)
{
    return allocate(bytes, __STDCPP_DEFAULT_NEW_ALIGNMENT__);
} ///< Ordinary scalar allocation is observed only in this executable.

ATLAS_MEMORY_CENSUS_CONTRACT
void* operator new[](std::size_t bytes)
{
    return allocate(bytes, __STDCPP_DEFAULT_NEW_ALIGNMENT__);
} ///< Array requests retain their exact requested extent.

ATLAS_MEMORY_CENSUS_CONTRACT
void* operator new(std::size_t bytes, std::align_val_t alignment)
{
    return allocate(bytes, static_cast<std::size_t>(alignment));
} ///< Overaligned storage uses the same generation accounting.

ATLAS_MEMORY_CENSUS_CONTRACT
void* operator new[](std::size_t bytes, std::align_val_t alignment)
{
    return allocate(bytes, static_cast<std::size_t>(alignment));
} ///< Preserve array alignment without mixing allocator families.

void operator delete(void* pointer) noexcept
{
    deallocate(pointer);
} ///< Retire ordinary scalar storage.

void operator delete[](void* pointer) noexcept
{
    deallocate(pointer);
} ///< Retire ordinary array storage.

void operator delete(void* pointer, std::size_t) noexcept
{
    deallocate(pointer);
} ///< Sized scalar delete preserves the original recorded extent.

void operator delete[](void* pointer, std::size_t) noexcept
{
    deallocate(pointer);
} ///< Sized array delete preserves the original recorded extent.

void operator delete(void* pointer, std::align_val_t) noexcept
{
    deallocate(pointer);
} ///< Match aligned scalar allocation.

void operator delete[](void* pointer, std::align_val_t) noexcept
{
    deallocate(pointer);
} ///< Match aligned array allocation.

void operator delete(void* pointer, std::size_t, std::align_val_t) noexcept
{
    deallocate(pointer);
} ///< Match sized aligned scalar deletion.

void operator delete[](void* pointer, std::size_t, std::align_val_t) noexcept
{
    deallocate(pointer);
} ///< Match sized aligned array deletion.
