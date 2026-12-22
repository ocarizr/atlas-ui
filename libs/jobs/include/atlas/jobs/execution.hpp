/**
 * @file
 * @brief Preflight validation for adapters that coordinate joined borrowed work.
 */
#pragma once

namespace atlas::jobs
{
/// @brief Whether this thread may perform blocking coordination outside jobs and observers.
[[nodiscard]] bool is_coordinator_thread() noexcept;

/// @brief Mark an inline notification as unable to wait, pump or drain work.
/// @details Nest on the calling thread. Destroy on that same thread before returning.
class [[nodiscard]] nonblocking_scope final
{
  public:
    nonblocking_scope() noexcept; ///< Save the enclosing thread restriction.
    ~nonblocking_scope();         ///< Restore it even when a callback exits early.
    nonblocking_scope(const nonblocking_scope&) = delete;            ///< Thread-local ownership.
    nonblocking_scope& operator=(const nonblocking_scope&) = delete; ///< No transfer.

  private:
    bool previous_; ///< A nested observer cannot grant coordination to the outer one.
};

/// @brief Throw from workers, executing callbacks or terminal observers before admitting work that
/// requires a coordinator wait.
void require_coordinator_thread();
} // namespace atlas::jobs
