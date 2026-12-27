/** @file @brief Concurrent PMR measurement for coordinator and worker benchmarks. */
#pragma once
#include <atomic>
#include <memory_resource>
#include <new>

namespace atlas::benchmarks
{
/// @brief Thread-safe requested-byte counters exclude allocator caches and non-PMR heaps.
class probe_resource final : public std::pmr::memory_resource
{
  public:
    std::atomic<std::size_t> live{0};  ///< Current successful requested bytes.
    std::atomic<std::size_t> peak{0};  ///< Maximum simultaneously requested bytes.
    std::atomic<std::size_t> calls{0}; ///< Allocation requests in the census interval.

    void reset()
    {
        calls = 0;
        peak = live.load();
    } ///< Reset only after all users have joined.

    /// @brief Let checked streaming requests use the same census as PMR-backed objects.
    void* try_acquire(std::size_t bytes, std::size_t alignment) noexcept
    {
        auto* data = ::operator new(bytes, std::align_val_t{alignment}, std::nothrow);
        if (data)
        {
            count(bytes);
        }

        return data;
    }

    /// @brief Release only accepted aligned streaming reservations.
    void release(void* data, std::size_t bytes, std::size_t alignment) noexcept
    {
        ::operator delete(data, bytes, std::align_val_t{alignment});
        live.fetch_sub(bytes);
    }

  private:
    /// @brief Account for one successful reservation.
    void count(std::size_t bytes) noexcept
    {
        ++calls;
        const auto current = live.fetch_add(bytes) + bytes;
        auto maximum = peak.load();
        while (maximum < current && !peak.compare_exchange_weak(maximum, current))
        {
        }
    }

    void* do_allocate(std::size_t bytes, std::size_t alignment) override
    {
        auto* result = std::pmr::new_delete_resource()->allocate(bytes, alignment);
        count(bytes);
        return result;
    } ///< Joined workers can share the same resource.

    void do_deallocate(void* pointer, std::size_t bytes, std::size_t alignment) override
    {
        std::pmr::new_delete_resource()->deallocate(pointer, bytes, alignment);
        live.fetch_sub(bytes);
    } ///< Counter lifetime is retained by every result.

    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override
    {
        return this == &other;
    } ///< No mutable test-global instrumentation.
};

} // namespace atlas::benchmarks
