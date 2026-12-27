/** @file
 * @brief Account for runtime PMR and explicitly checked storage under one owner. */
#pragma once
#include <atlas/memory/checked_resource.hpp>
#include <memory>
#include <memory_resource>

namespace atlas::memory
{
/// @brief Keep the standard PMR contract separate from recoverable allocation requests.
class runtime_resource final : public std::pmr::memory_resource
{
  public:
    /// @brief Enable accounting for both paths without changing the global PMR default.
    explicit runtime_resource(resource_options options = {}) noexcept : checked_{options}
    {
    }

    /// @brief Return refusal explicitly using the build-selected Atlas backend.
    [[nodiscard]] result<allocation, allocation_errc>
    try_allocate(std::size_t bytes, std::size_t alignment = alignof(std::max_align_t)) noexcept
    {
        return checked_.try_allocate(bytes, alignment);
    }

    /// @brief Acquire raw storage for clients retaining the resource until release.
    [[nodiscard]] void* try_acquire(std::size_t bytes, std::size_t alignment) noexcept
    {
        const auto result = checked_.try_allocate_bytes(bytes, std::align_val_t{alignment});
        return result.has_value() ? *result.value_if() : nullptr;
    }

    /// @brief Match a successful raw acquisition with its original size and alignment.
    void release(void* data, std::size_t bytes, std::size_t alignment) noexcept
    {
        checked_.release_bytes(data, bytes, alignment);
    }

    /// @brief Account for requested bytes once regardless of which interface owns the block.
    [[nodiscard]] allocation_statistics statistics() const noexcept
    {
        return checked_.statistics();
    }

  private:
    /// @brief Keep container storage on the standard runtime resource. Only count successful calls.
    void* do_allocate(std::size_t bytes, std::size_t alignment) override
    {
        auto* data = std::pmr::new_delete_resource()->allocate(bytes, alignment);
        checked_.record_allocation(bytes);
        return data;
    }

    /// @brief Return the block to the same runtime with its original size and alignment.
    void do_deallocate(void* pointer, std::size_t bytes, std::size_t alignment) noexcept override
    {
        std::pmr::new_delete_resource()->deallocate(pointer, bytes, alignment);
        checked_.record_deallocation(bytes);
    }

    /// @brief Preserve accounting ownership even when the upstream runtime is shared.
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override
    {
        return this == &other;
    }

    checked_resource checked_; ///< Explicit allocations and common statistics.
};

/// @brief Retain the resource through the last consumer or retained payload.
[[nodiscard]] inline std::shared_ptr<runtime_resource>
make_runtime_resource(resource_options options = {})
{
    return std::make_shared<runtime_resource>(options);
}
} // namespace atlas::memory
