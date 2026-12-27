/** @file @brief Bound private storage preparation before publishing mutable UI state. */
#pragma once
#include <cstddef>
#include <limits>
#include <memory_resource>

namespace atlas::ui::detail
{
/// @brief Count admitted owner-thread storage stages independently from STL allocator internals.
class preparation_limit
{
  public:
    static constexpr auto unlimited = std::numeric_limits<std::size_t>::max(); ///< Default ceiling.

    explicit preparation_limit(std::size_t stages = unlimited)
        : remaining_(stages), previous_(active)
    {
        active = this;
    } ///< Scope this limit to the initiating thread.

    ~preparation_limit()
    {
        active = previous_;
    } ///< Restore the enclosing policy.

    preparation_limit(const preparation_limit&) = delete; ///< Keep the active address stable.
    preparation_limit& operator=(const preparation_limit&) = delete; ///< One restoration only.

    void reset(std::size_t stages = unlimited) noexcept
    {
        count_ = 0;
        remaining_ = stages;
    } ///< Begin a fresh admission interval.

    [[nodiscard]] std::size_t count() const noexcept
    {
        return count_;
    } ///< Admitted stages.

    /// @brief Refuse before asking a non-fallible allocator to provide unavailable storage.
    [[nodiscard]] static bool admit(std::pmr::memory_resource* resource) noexcept
    {
        if (resource == std::pmr::null_memory_resource() || !resource)
        {
            return false;
        }

        if (!active)
        {
            return true;
        }

        if (active->remaining_ == 0)
        {
            return false;
        }

        --active->remaining_;
        ++active->count_;
        return true;
    }

  private:
    static inline thread_local preparation_limit* active{}; ///< No cross-thread mutable policy.
    std::size_t remaining_;       ///< Number of admitted preparation steps still available.
    std::size_t count_{};         ///< Successful admissions since reset.
    preparation_limit* previous_; ///< Outer scope.
};
} // namespace atlas::ui::detail
