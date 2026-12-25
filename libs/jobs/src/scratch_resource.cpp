/**
 * @file
 * @brief Synchronized task-local monotonic storage with explicit upstream ownership.
 */

#include "scratch_resource.hpp"

#include <algorithm>
#include <bit>
#include <limits>
#include <new>

namespace atlas::jobs::detail
{
/// @brief Initialize task-owned synchronized monotonic resource with bounded reserved storage and
/// bulk reclamation.
scratch_resource::scratch_resource(scratch_options options) : options_{options}
{
}

/// @brief Release the default aligned allocation or the matching custom resource block.
void scratch_resource::block_deleter::operator()(std::byte* pointer) const noexcept
{
    if (upstream == std::pmr::new_delete_resource())
    {
        ::operator delete(pointer, static_cast<std::align_val_t>(alignment));
        return;
    }

    upstream->deallocate(pointer, size, alignment);
}

/// @brief Reserve an aligned scratch block within the configured per-task byte budget.
bool scratch_resource::add_block(std::size_t bytes, std::align_val_t requested_alignment)
{
    const auto remaining = options_.max_reserved_bytes - statistics_.reserved_bytes;
    if (bytes > remaining)
    {
        return false;
    }

    const auto size = std::min(std::max(options_.block_size, bytes), remaining);
    const auto alignment =
        std::max(static_cast<std::size_t>(requested_alignment), alignof(std::max_align_t));
    auto* pointer = static_cast<std::byte*>(
        options_.upstream == std::pmr::new_delete_resource()
            ? ::operator new(size, static_cast<std::align_val_t>(alignment), std::nothrow)
            : options_.upstream->allocate(size, alignment));
    if (!pointer)
    {
        return false;
    }

    block pending{{pointer, block_deleter{options_.upstream, size, alignment}}, size};
    blocks_.push_back(std::move(pending));
    statistics_.reserved_bytes += size;
    ++statistics_.block_count;
    return true;
}

/// @brief Allocate aligned temporary storage from this task's synchronized monotonic blocks.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
void* scratch_resource::try_allocate(std::size_t bytes, std::size_t alignment)
{
    if (!std::has_single_bit(alignment))
    {
        return nullptr;
    }

    const auto needed = std::max<std::size_t>(bytes, 1);
    const std::lock_guard lock{mutex_};
    if (bytes > std::numeric_limits<std::size_t>::max() - statistics_.requested_bytes)
    {
        return nullptr;
    }

    void* pointer = nullptr;
    std::size_t space = 0;
    if (!blocks_.empty())
    {
        auto& last = blocks_.back();
        pointer = last.data.get() + last.used;
        space = last.size - last.used;
    }

    if (!pointer || !std::align(alignment, needed, pointer, space))
    {
        if (!add_block(needed, static_cast<std::align_val_t>(alignment)))
        {
            return nullptr;
        }

        pointer = blocks_.back().data.get();
    }

    auto& last = blocks_.back();
    last.used =
        static_cast<std::size_t>(static_cast<std::byte*>(pointer) - last.data.get()) + needed;
    ++statistics_.allocation_calls;
    statistics_.requested_bytes += bytes;
    return pointer;
}

/// @brief Return an observational snapshot of this instance's counters without resetting them.
scratch_statistics scratch_resource::statistics() const
{
    const std::lock_guard lock{mutex_};
    return statistics_;
}
} // namespace atlas::jobs::detail
