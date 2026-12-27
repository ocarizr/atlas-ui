/**
 * @file
 * @brief Synchronized task-local monotonic storage with explicit upstream ownership.
 */

#pragma once

#include <atlas/jobs/job_memory.hpp>

#include <memory>
#include <mutex>
#include <vector>

namespace atlas::jobs::detail
{
/// @brief Task-owned synchronized monotonic resource with bounded reserved storage and bulk
/// reclamation.
class scratch_resource final : public scratch_allocator
{
  public:
    /// @brief Initialize task-owned synchronized monotonic resource with bounded reserved storage
    /// and bulk reclamation.
    explicit scratch_resource(scratch_options options);
    /// @brief Return an observational snapshot of this instance's counters without resetting them.
    scratch_statistics statistics() const;
    /// @brief Allocate temporary storage or leave the arena unchanged on invalid requests.
    [[nodiscard]] void* try_allocate(std::size_t bytes, std::size_t alignment) override;

  private:
    /// @brief Upstream-aware deleter preserving the block's byte size and alignment at release.
    struct block_deleter
    {
        /// @brief Borrowed upstream allocator; it must outlive allocations and support concurrent
        /// scopes.
        std::pmr::memory_resource* upstream;
        /// @brief Exact requested byte count or allocation extent in the enclosing record.
        std::size_t size;
        /// @brief Alignment retained for correct upstream allocation/release.
        std::size_t alignment;
        /// @brief Return the block through its matching allocator and alignment family.
        void operator()(std::byte* pointer) const noexcept;
    };

    /// @brief One owned scratch block and its allocation cursor; individual frees do not reclaim
    /// it.
    struct block
    {
        /// @brief Owned scratch block backing storage with its original upstream-aware deleter.
        std::unique_ptr<std::byte, block_deleter> data;
        /// @brief Exact requested byte count or allocation extent in the enclosing record.
        std::size_t size;
        /// @brief Byte cursor already allocated within this scratch block.
        std::size_t used{0};
    };

    /// @brief Reserve an aligned scratch block within the configured per-task byte budget.
    [[nodiscard]] bool add_block(std::size_t bytes, std::align_val_t alignment);
    /// @brief Immutable policy/configuration retained by this object.
    scratch_options options_;
    /// @brief Synchronization for this object's shared mutable storage.
    mutable std::mutex mutex_;
    /// @brief Owned monotonic scratch blocks reclaimed together at scope completion.
    std::vector<block> blocks_;
    /// @brief Successful allocation/high-water statistics for this resource.
    scratch_statistics statistics_;
};
} // namespace atlas::jobs::detail
