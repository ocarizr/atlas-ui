/** @file @brief Bounded mapper lists constructed in a single checked byte reservation. */
#pragma once
#include <algorithm>
#include <cassert>
#include <memory>
#include <span>
#include <type_traits>

namespace atlas::input
{
/// @brief Typed slots for validated mapper limits. No growth or ownership of backing bytes.
template <typename T> class input_list
{
    static_assert(std::is_nothrow_default_constructible_v<T> &&
                  std::is_nothrow_move_assignable_v<T>);

  public:
    /// @brief Limits are capped before this calculation, including the transition multiplier.
    static constexpr std::size_t bytes(std::size_t count) noexcept
    {
        return sizeof(T) * count + alignof(T) - 1;
    }

    /// @brief Carve out aligned live slots after checking the complete reservation.
    input_list(std::span<std::byte>& remaining, std::size_t count) noexcept
    {
        auto size = bytes(count);
        void* start = remaining.data();
        auto* storage = std::align(alignof(T), sizeof(T) * count, start, size);
        slots_ = {::new (storage) T[count]{}, count};
        remaining = remaining.subspan(bytes(count));
    }

    /// @brief End the lifetimes of the slots before releasing or returning their backing bytes.
    ~input_list()
    {
        std::destroy_n(slots_.data(), slots_.size());
    }

    input_list(const input_list&) = delete;            ///< Slot ownership is unique.
    input_list& operator=(const input_list&) = delete; ///< Use copy_from for preflight state.

    T* begin() noexcept
    {
        return slots_.data();
    } ///< First active slot.

    const T* begin() const noexcept
    {
        return slots_.data();
    } ///< Read-only first slot.

    T* end() noexcept
    {
        return begin() + count_;
    } ///< End of the active prefix.

    const T* end() const noexcept
    {
        return begin() + count_;
    } ///< End of the read-only prefix.

    std::size_t size() const noexcept
    {
        return count_;
    } ///< Active slots.

    T& operator[](std::size_t index) noexcept
    {
        return slots_[index];
    } ///< Validated index.

    T& back() noexcept
    {
        return slots_[count_ - 1];
    } ///< Last appended item.

    void clear() noexcept
    {
        std::fill(begin(), end(), T{});
        count_ = 0;
    } ///< Drop retained processor references immediately.

    /// @brief Capacity is checked by the admission operation before appending a group.
    void push_back(T value) noexcept
    {
        assert(count_ < slots_.size());
        slots_[count_++] = std::move(value);
    }

    /// @brief Insert a control in sorted order, after checking the configured limit.
    void insert(T* position, T value) noexcept
    {
        assert(count_ < slots_.size());
        std::move_backward(position, end(), end() + 1);
        *position = std::move(value);
        ++count_;
    }

    /// @brief Only used for trivial physical state records without owned resources.
    template <typename Predicate> void erase_if(Predicate predicate) noexcept
    {
        static_assert(std::is_trivially_copyable_v<T>);
        count_ = static_cast<std::size_t>(std::remove_if(begin(), end(), predicate) - begin());
    }

    /// @brief Snapshot bounded physical state into equally sized preflight scratch.
    void copy_from(const input_list& source) noexcept
    {
        assert(slots_.size() == source.slots_.size());
        std::copy(source.begin(), source.end(), begin());
        count_ = source.size();
    }

    /// @brief Publish a fully validated replacement mapping in constant time.
    void swap(input_list& other) noexcept
    {
        std::swap(slots_, other.slots_);
        std::swap(count_, other.count_);
    }

  private:
    std::span<T> slots_;  ///< Aligned slice within the full reservation.
    std::size_t count_{}; ///< Logical entries in use.
};
} // namespace atlas::input
