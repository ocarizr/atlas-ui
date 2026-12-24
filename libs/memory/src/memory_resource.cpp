/** @file @brief Replaceable PMR resource implementation. */
#include <algorithm>
#include <atlas/memory/memory_resource.hpp>
#include <bit>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>
#if defined(ATLAS_MEMORY_MIMALLOC)
#include <mimalloc.h>
#endif

namespace atlas::memory
{
/// @brief Keep all metadata needed for release inline.
allocation::allocation(memory_resource& owner, std::span<std::byte> bytes,
                       std::size_t alignment) noexcept
    : owner_{&owner}, bytes_{bytes}, alignment_{alignment}
{
}

/// @brief Invalidate both the borrow and the release obligation in the source.
allocation::allocation(allocation&& other) noexcept
    : owner_{std::exchange(other.owner_, nullptr)}, bytes_{std::exchange(other.bytes_, {})},
      alignment_{other.alignment_}
{
}

/// @brief Pair checked allocation with the matching backend release even for empty spans.
allocation::~allocation()
{
    if (!owner_)
    {
        return;
    }

#if defined(ATLAS_MEMORY_MIMALLOC)
    mi_free_size_aligned(bytes_.data(), std::max(bytes_.size(), std::size_t{1}), alignment_);
#else
    ::operator delete(bytes_.data(), std::align_val_t{alignment_});
#endif
    owner_->record_deallocation(bytes_.size());
}

/// @brief Store observation policy without changing process-global allocator state.
memory_resource::memory_resource(resource_options options) noexcept : options_{options}
{
}

/// @brief Bypass the throwing PMR entry point and check backend admission directly.
result<allocation, allocation_errc> memory_resource::try_allocate(std::size_t bytes,
                                                                  std::size_t alignment) noexcept
{
    /// @brief Both allocation ownership and failure codes fit inline.
    using outcome = result<allocation, allocation_errc>;
    constexpr auto maximum = static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max());
    if (!std::has_single_bit(alignment) || alignment > maximum)
    {
        return outcome::failure(allocation_errc::invalid_alignment);
    }

    if (bytes > maximum)
    {
        return outcome::failure(allocation_errc::invalid_size);
    }

    const auto size = std::max(bytes, std::size_t{1});
#if defined(ATLAS_MEMORY_MIMALLOC)
    void* pointer = mi_malloc_aligned(size, alignment);
#else
    void* pointer = ::operator new(size, std::align_val_t{alignment}, std::nothrow);
#endif
    if (!pointer)
    {
        return outcome::failure(allocation_errc::exhausted);
    }

    record_allocation(bytes);
    return outcome::success(
        allocation{*this, {static_cast<std::byte*>(pointer), bytes}, alignment});
}

/// @brief Expose the configured backend rather than implying all profiles use mimalloc.
std::string_view memory_resource::backend_name() const noexcept
{
#if defined(ATLAS_MEMORY_MIMALLOC)
    return "mimalloc";
#else
    return "system";
#endif
}

/// @brief Counters are observational snapshots, not one transaction across concurrent calls.
allocation_statistics memory_resource::statistics() const noexcept
{
    return {allocations_.load(std::memory_order_relaxed),
            deallocations_.load(std::memory_order_relaxed), live_.load(std::memory_order_relaxed),
            peak_.load(std::memory_order_relaxed)};
}

/// @brief Normalize empty requests while preserving caller-visible byte accounting.
void* memory_resource::do_allocate(std::size_t bytes, std::size_t alignment)
{
    if (!std::has_single_bit(alignment))
    {
        throw std::invalid_argument{"Allocation alignment must be a power of two"};
    }

    if (bytes > static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max()))
    {
        throw std::bad_alloc{};
    }

#if defined(ATLAS_MEMORY_MIMALLOC)
    void* pointer = mi_malloc_aligned(std::max(bytes, std::size_t{1}), alignment);
    if (!pointer)
    {
        throw std::bad_alloc{};
    }
#else
    void* pointer =
        std::pmr::new_delete_resource()->allocate(std::max(bytes, std::size_t{1}), alignment);
#endif
    record_allocation(bytes);
    return pointer;
}

/// @brief Count only successful requests, excluding backend alignment or empty-size padding.
void memory_resource::record_allocation(std::size_t bytes) noexcept
{
    if (options_.collect_statistics)
    {
        const auto current = live_.fetch_add(bytes, std::memory_order_relaxed) + bytes;
        auto maximum = peak_.load(std::memory_order_relaxed);
        while (maximum < current &&
               !peak_.compare_exchange_weak(maximum, current, std::memory_order_relaxed))
        {
        }

        allocations_.fetch_add(1, std::memory_order_relaxed);
    }
}

/// @brief The PMR contract supplies the original size and alignment for paired deallocation.
void memory_resource::do_deallocate(void* pointer, std::size_t bytes, std::size_t alignment)
{
#if defined(ATLAS_MEMORY_MIMALLOC)
    mi_free_size_aligned(pointer, std::max(bytes, std::size_t{1}), alignment);
#else
    std::pmr::new_delete_resource()->deallocate(pointer, std::max(bytes, std::size_t{1}),
                                                alignment);
#endif
    record_deallocation(bytes);
}

/// @brief Decrement live ownership without changing its high-water mark.
void memory_resource::record_deallocation(std::size_t bytes) noexcept
{
    if (options_.collect_statistics)
    {
        live_.fetch_sub(bytes, std::memory_order_relaxed);
        deallocations_.fetch_add(1, std::memory_order_relaxed);
    }
}

/// @brief Equal backend names do not authorize bypassing another adapter's accounting.
bool memory_resource::do_is_equal(const std::pmr::memory_resource& other) const noexcept
{
    return this == &other;
}

/// @brief Share ownership without exposing vendor types or creating a per-thread private heap.
std::shared_ptr<memory_resource> make_resource(resource_options options)
{
    return std::make_shared<memory_resource>(options);
}
} // namespace atlas::memory
