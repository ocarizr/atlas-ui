/** @file @brief Sentinel-free FIFO ownership with stable arbitrary-node transfer for ready DAGs. */
#pragma once
#include "preparation_limit.hpp"
#include <cstddef>
#include <iterator>
#include <memory>
#include <type_traits>
#include <utility>

namespace atlas::jobs::detail
{
/// @brief Own populated ready nodes; publication/selection transfer links in constant time.
template <typename T> class prepared_queue
{
    /// @brief Doubly linked nodes permit prepared graph entries to leave the pending set in O(1).
    struct node
    {
        /// @brief Construct before changing queue links, preserving strong preparation cleanup.
        template <typename... Args>
        explicit node(Args&&... args) : value(std::forward<Args>(args)...)
        {
        }

        T value; ///< May own user callbacks; destruction belongs outside scheduler locks.
        node* previous{nullptr}; ///< Borrowed predecessor within exactly one owning queue.
        node* next{nullptr};     ///< Borrowed successor; the queue owns all populated nodes.
    };

    /// @brief Stable borrowed node identity retained by a pending graph entry.
    template <bool Const> class cursor
    {
        friend class prepared_queue; ///< Queue transfer operates on node identity, never on values.
        using node_pointer = std::conditional_t<Const, const node*, node*>; ///< Preserve constness.
      public:
        using value_type = T;                   ///< Standard forward iterator value type.
        using difference_type = std::ptrdiff_t; ///< Standard iterator distance.
        using reference = std::conditional_t<Const, const T&, T&>; ///< Borrow stable payloads.
        using pointer = std::conditional_t<Const, const T*, T*>;   ///< Preserve const access.
        using iterator_category = std::forward_iterator_tag; ///< No sentinel decrement operation.

        explicit cursor(node_pointer current = nullptr) : current_{current}
        {
        } ///< Null denotes end.

        reference operator*() const
        {
            return current_->value;
        } ///< Borrow without relocating.

        pointer operator->() const
        {
            return std::addressof(current_->value);
        } ///< Stable address.

        cursor& operator++()
        {
            current_ = current_->next;
            return *this;
        } ///< Follow FIFO order.

        cursor operator++(int)
        {
            auto before = *this;
            ++*this;
            return before;
        } ///< Retain old position.

        bool operator==(const cursor&) const = default; ///< Compare node identities.
      private:
        node_pointer current_; ///< Valid until its node is destroyed, including after transfer.
    };

  public:
    using iterator = cursor<false>;      ///< Mutable prepared entry identity.
    using const_iterator = cursor<true>; ///< Read-only traversal without owning callbacks.
    prepared_queue() = default;          ///< Empty queues allocate no sentinel.
    prepared_queue(const prepared_queue&) = delete;            ///< Node ownership is unique.
    prepared_queue& operator=(const prepared_queue&) = delete; ///< No callback copies.

    prepared_queue(prepared_queue&& other) noexcept
    {
        append(other);
    } ///< Transfer without allocation.

    prepared_queue& operator=(prepared_queue&& other) noexcept
    {
        if (this != &other)
        {
            clear();
            append(other);
        }

        return *this;
    } ///< Retire old entries before adopting new ownership.

    ~prepared_queue()
    {
        clear();
    } ///< Iterative teardown regardless of queue depth.

    bool empty() const noexcept
    {
        return !head_;
    } ///< No heap head is needed.

    std::size_t size() const noexcept
    {
        return size_;
    } ///< Protected ready count in O(1).

    T& front() noexcept
    {
        return head_->value;
    } ///< Requires a populated queue.

    const T& front() const noexcept
    {
        return head_->value;
    } ///< Requires a populated queue.

    iterator begin() noexcept
    {
        return iterator{head_};
    } ///< Borrow first entry.

    iterator end() noexcept
    {
        return iterator{};
    } ///< Null follows the tail.

    const_iterator begin() const noexcept
    {
        return const_iterator{head_};
    } ///< Const traversal.

    const_iterator end() const noexcept
    {
        return const_iterator{};
    } ///< Null follows the tail.

    iterator last() noexcept
    {
        return iterator{tail_};
    } ///< Stable identity of a prepared tail.

    /// @brief Allocate/construct one value before attaching it; callers prepare outside locks.
    template <typename... Args> [[nodiscard]] T* emplace_back(Args&&... args)
    {
        auto prepared = preparation_limit::allocate<node>(std::forward<Args>(args)...);
        if (!prepared)
        {
            return nullptr;
        }

        prepared->previous = tail_;
        if (tail_)
        {
            tail_->next = prepared.get();
        }
        else
        {
            head_ = prepared.get();
        }

        tail_ = prepared.release();
        ++size_;
        return &tail_->value;
    }

    /// @brief Transfer all entries from a distinct queue without allocation or payload moves.
    void append(prepared_queue& source) noexcept
    {
        if (source.empty())
        {
            return;
        }

        if (tail_)
        {
            tail_->next = source.head_;
        }
        else
        {
            head_ = source.head_;
        }

        source.head_->previous = tail_;
        tail_ = std::exchange(source.tail_, nullptr);
        size_ += std::exchange(source.size_, 0);
        source.head_ = nullptr;
    }

    /// @brief Take one existing entry from a distinct owning queue, preserving all other iterators.
    void take(prepared_queue& source, iterator entry) noexcept
    {
        auto* selected = entry.current_;
        if (selected->previous)
        {
            selected->previous->next = selected->next;
        }
        else
        {
            source.head_ = selected->next;
        }

        if (selected->next)
        {
            selected->next->previous = selected->previous;
        }
        else
        {
            source.tail_ = selected->previous;
        }

        --source.size_;
        selected->previous = tail_;
        selected->next = nullptr;
        if (tail_)
        {
            tail_->next = selected;
        }
        else
        {
            head_ = selected;
        }

        tail_ = selected;
        ++size_;
    }

    /// @brief Destroy entries iteratively outside locks whenever payloads can run user cleanup.
    void clear() noexcept
    {
        while (head_)
        {
            std::unique_ptr<node> retired{head_};
            head_ = head_->next;
            if (head_)
            {
                head_->previous = nullptr;
            }
            else
            {
                tail_ = nullptr;
            }

            --size_;
        }
    }

  private:
    node* head_{nullptr}; ///< Exclusive node ownership starts here; links themselves are borrowed.
    node* tail_{nullptr}; ///< Constant-time append without a heap sentinel.
    std::size_t size_{0}; ///< Count follows transfers, never scans a queue under the pool mutex.
};
} // namespace atlas::jobs::detail
