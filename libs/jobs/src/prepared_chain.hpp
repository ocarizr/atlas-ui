/** @file @brief Sentinel-free owned links prepared outside scheduler publication locks. */
#pragma once
#include "preparation_limit.hpp"
#include <cstddef>
#include <iterator>
#include <memory>
#include <type_traits>
#include <utility>

namespace atlas::jobs::detail
{
/// @brief Own only populated links, with allocation-free stable-address FIFO transfer.
template <typename T> class prepared_chain
{
    /// @brief One populated link; no node exists for an empty chain.
    struct node
    {
        explicit node(T&& input) : value(std::move(input))
        {
        } ///< Preparation owns allocation and value construction before publication.

        T value; ///< Dependency or cycle metadata retained until its owning scope retires.
        std::unique_ptr<node> next; ///< Unique forward ownership; teardown is iterative.
    };

    /// @brief Borrow stable node identities without retaining user-owned state.
    template <bool Const> class cursor
    {
        /// @brief Const chains expose only const metadata.
        using node_pointer = std::conditional_t<Const, const node*, node*>;

      public:
        using value_type = T;                   ///< Standard forward-iterator value type.
        using difference_type = std::ptrdiff_t; ///< Standard forward-iterator distance.
        using reference = std::conditional_t<Const, const T&, T&>; ///< Preserve const access.
        using pointer = std::conditional_t<Const, const T*, T*>;   ///< Borrow stable metadata.
        using iterator_category = std::forward_iterator_tag; ///< Links support forward traversal.

        explicit cursor(node_pointer value = nullptr) : current_(value)
        {
        } ///< Empty cursor denotes the end.

        reference operator*() const
        {
            return current_->value;
        } ///< Borrow without moving ownership.

        pointer operator->() const
        {
            return std::addressof(current_->value);
        } ///< Node transfer preserves this address.

        cursor& operator++()
        {
            current_ = current_->next.get();
            return *this;
        } ///< Advance to the next prepared link.

        cursor operator++(int)
        {
            const auto previous = *this;
            ++*this;
            return previous;
        } ///< Preserve the previous cursor for standard iteration.

        bool operator==(const cursor&) const = default; ///< Compare node identity.

      private:
        node_pointer current_; ///< Borrowed while the owning chain/node remains alive.
    };

  public:
    prepared_chain() = default;                     ///< Empty storage owns no heap sentinel.
    prepared_chain(const prepared_chain&) = delete; ///< Ownership cannot be duplicated.
    prepared_chain& operator=(const prepared_chain&) = delete; ///< Ownership cannot be duplicated.

    prepared_chain(prepared_chain&& other) noexcept
        : head_(std::move(other.head_)), tail_(std::exchange(other.tail_, nullptr))
    {
    } ///< Move without allocating or relocating values.

    prepared_chain& operator=(prepared_chain&& other) noexcept
    {
        if (this != &other)
        {
            clear();
            head_ = std::move(other.head_);
            tail_ = std::exchange(other.tail_, nullptr);
        }

        return *this;
    } ///< Retire existing values before adopting the prepared chain.

    ~prepared_chain()
    {
        clear();
    } ///< Avoid recursive unique_ptr teardown for arbitrarily deep fan-out.

    bool empty() const noexcept
    {
        return !head_;
    } ///< No size counter is needed for dependency publication.

    T& front() noexcept
    {
        return head_->value;
    } ///< Requires a nonempty chain.

    auto begin() noexcept
    {
        return cursor<false>{head_.get()};
    } ///< Mutable metadata is accessed only by its preparation or scheduler owner.

    auto end() noexcept
    {
        return cursor<false>{};
    } ///< Empty cursor follows the tail.

    auto begin() const noexcept
    {
        return cursor<true>{head_.get()};
    } ///< Const traversal does not retain task states.

    auto end() const noexcept
    {
        return cursor<true>{};
    } ///< Empty cursor follows the tail.

    [[nodiscard]] bool push_back(T value)
    {
        prepared_chain prepared;
        prepared.head_ = preparation_limit::allocate<node>(std::move(value));
        if (!prepared.head_)
        {
            return false;
        }

        prepared.tail_ = prepared.head_.get();
        append(prepared);
        return true;
    } ///< Allocate only during preparation, with strong failure cleanup.

    void append(prepared_chain& source) noexcept
    {
        if (source.empty())
        {
            return;
        }

        auto& next = tail_ ? tail_->next : head_;
        next = std::move(source.head_);
        tail_ = std::exchange(source.tail_, nullptr);
    } ///< Transfer an entire distinct chain without allocation or value destruction.

    void take_front(prepared_chain& source) noexcept
    {
        auto first = std::move(source.head_);
        source.head_ = std::move(first->next);
        if (source.empty())
        {
            source.tail_ = nullptr;
        }

        auto* last = first.get();
        auto& next = tail_ ? tail_->next : head_;
        next = std::move(first);
        tail_ = last;
    } ///< Transfer one stable link from a nonempty, distinct source.

    void clear() noexcept
    {
        while (head_)
        {
            auto first = std::move(head_);
            head_ = std::move(first->next);
        }

        tail_ = nullptr;
    } ///< Call outside scheduler locks when values can own user cleanup.

  private:
    std::unique_ptr<node> head_; ///< Own exactly the populated links.
    node* tail_{nullptr};        ///< Append in constant time without a heap sentinel.
};
} // namespace atlas::jobs::detail
