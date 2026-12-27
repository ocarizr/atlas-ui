/** @file @brief Checked, origin-local storage for scheduler publication nodes. */
#pragma once

#include <cstddef>
#include <memory>
#include <new>
#include <utility>

namespace atlas::jobs::detail
{
/// @brief Bound publication-node allocations during one synchronous preparation scope.
/// The default is unbounded. Nested scopes restore their caller's remaining quota.
class preparation_limit
{
  public:
    explicit preparation_limit(std::size_t requests) noexcept
        : remaining_{requests}, previous_{std::exchange(active, this)}
    {
    } ///< Borrow this thread's preparation context until destruction.

    ~preparation_limit()
    {
        active = previous_;
    } ///< Restore before any further submission on the same thread.

    preparation_limit(const preparation_limit&) = delete;            ///< Stable scoped identity.
    preparation_limit& operator=(const preparation_limit&) = delete; ///< Unique restoration.

    /// @brief Exhaustion leaves ownership with the caller, including rvalue arguments.
    template <typename T, typename... Args>
    [[nodiscard]] static std::unique_ptr<T> allocate(Args&&... args)
    {
        if (active)
        {
            if (active->remaining_ == 0)
            {
                return {};
            }

            --active->remaining_;
        }

        return std::unique_ptr<T>{new (std::nothrow) T(std::forward<Args>(args)...)};
    }

  private:
    static inline thread_local preparation_limit* active{}; ///< No shared inter-thread state.
    std::size_t remaining_;                                 ///< Node requests left on this origin.
    preparation_limit* previous_;                           ///< Enclosing scope, if present.
};
} // namespace atlas::jobs::detail
