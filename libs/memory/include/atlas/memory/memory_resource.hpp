/**
 * @file
 * @brief Compatibility adapter for callers that support the standard PMR failure contract.
 */
#pragma once

#if !defined(_CPPUNWIND) && !defined(__cpp_exceptions) && !defined(__EXCEPTIONS)
#error Standard PMR failures require unwinding. Include <atlas/memory/checked_resource.hpp> instead.
#endif

#include <atlas/memory/checked_resource.hpp>
#include <memory>
#include <memory_resource>

namespace atlas::memory
{
/// @brief Adapt checked allocation to PMR in the caller's exception-enabled translation unit.
/// The resource must outlive borrowing PMR containers, scratch scopes and checked allocations.
class memory_resource final : public std::pmr::memory_resource
{
  public:
    /// @brief Select observation policy without changing the process-wide PMR default.
    explicit memory_resource(resource_options options = {}) noexcept : resource_{options}
    {
    }

    /// @brief Request owned, aligned bytes without using PMR allocation.
    [[nodiscard]] result<allocation, allocation_errc>
    try_allocate(std::size_t bytes, std::size_t alignment = alignof(std::max_align_t)) noexcept
    {
        return resource_.try_allocate(bytes, alignment);
    }

    /// @brief Identify the selected backend, including the ASan fallback.
    [[nodiscard]] std::string_view backend_name() const noexcept
    {
        return resource_.backend_name();
    }

    /// @brief Sample the combined counters for both access paths.
    [[nodiscard]] allocation_statistics statistics() const noexcept
    {
        return resource_.statistics();
    }

  private:
    /// @brief Standard PMR exhaustion is reported only after the checked call has returned.
    void* do_allocate(std::size_t bytes, std::size_t alignment) override
    {
        const auto attempt = resource_.try_allocate_bytes(bytes, std::align_val_t{alignment});
        if (const auto* storage = attempt.value_if())
        {
            return *storage;
        }

        // This upstream always reports std::bad_alloc. Its alignment must itself be valid.
        return std::pmr::null_memory_resource()->allocate(bytes);
    }

    /// @brief Pair PMR calls with the same backend used for checked ownership.
    void do_deallocate(void* pointer, std::size_t bytes, std::size_t alignment) noexcept override
    {
        resource_.release_bytes(pointer, bytes, alignment);
    }

    /// @brief Cross-resource deallocation would invalidate accounting and lifetime guarantees.
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override
    {
        return this == &other;
    }

    checked_resource resource_; ///< Shared backend policy and counters for this adapter.
};

/// @brief Share a PMR adapter and its accounting across consumers with independent lifetimes.
[[nodiscard]] inline std::shared_ptr<memory_resource> make_resource(resource_options options = {})
{
    return std::make_shared<memory_resource>(options);
}
} // namespace atlas::memory
