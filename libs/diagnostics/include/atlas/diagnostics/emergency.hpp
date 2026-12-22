/**
 * @file
 * @brief Fixed-storage memory failure reports with deferred output.
 */
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

namespace atlas::diagnostics
{
/// @brief Numeric copy of the primary failure. The caller owns the original error.
struct memory_failure
{
    std::uint32_t code;          ///< Caller-defined domain code.
    std::size_t requested_bytes; ///< Original request size.
    std::size_t alignment;       ///< Original requested alignment.
};

/// @brief Coordinator-only output. Decline a record by returning false.
class emergency_output
{
  public:
    /// @brief Release the caller's output independently of the log.
    virtual ~emergency_output() = default;
    /// @brief Consume a copy during drain, never on admission.
    virtual bool write(memory_failure failure) noexcept = 0;
};

/// @brief Independently sampled lifetime losses.
struct emergency_statistics
{
    std::uint64_t dropped;       ///< Disabled, busy, full or closed at admission.
    std::uint64_t sink_failures; ///< Admitted records declined by the output.
};

/// @brief Concurrent best-effort admission. Caller-provided storage is exclusively borrowed
/// until all operations finish. Drain explicitly before destruction.
class emergency_log final
{
    std::span<memory_failure> records_;          ///< Empty storage disables admission.
    std::size_t count_{};                        ///< Prefix occupied by admitted records.
    std::atomic_flag busy_{};                    ///< Reject contention and reentry without waiting.
    std::atomic<bool> closed_{};                 ///< Closing preserves records for a final drain.
    std::atomic<std::uint64_t> dropped_{};       ///< Unadmitted records.
    std::atomic<std::uint64_t> sink_failures_{}; ///< Failed output calls.

  public:
    /// @brief Bind fixed storage without creating a backend.
    explicit emergency_log(std::span<memory_failure> records = {}) noexcept : records_{records}
    {
    }

    /// @brief Attempt one bounded copy without invoking an output, formatter or allocator.
    [[nodiscard]] bool report(memory_failure failure) noexcept
    {
        if (busy_.test_and_set(std::memory_order_acquire))
        {
            ++dropped_;
            return false;
        }

        const bool accepted = !closed_.load() && count_ < records_.size();
        if (accepted)
        {
            records_[count_++] = failure;
        }
        else
        {
            ++dropped_;
        }

        busy_.clear(std::memory_order_release);
        return accepted;
    }

    /// @brief Retire a batch in admission order. Return false on contention or any output failure.
    /// New reports during drain are dropped, including those from the output itself.
    [[nodiscard]] bool drain(emergency_output& output) noexcept
    {
        if (busy_.test_and_set(std::memory_order_acquire))
        {
            return false;
        }

        bool complete = true;
        for (std::size_t index = 0; index < count_; ++index)
        {
            if (!output.write(records_[index]))
            {
                ++sink_failures_;
                complete = false;
            }
        }

        count_ = 0;
        busy_.clear(std::memory_order_release);
        return complete;
    }

    /// @brief Close admission. Join producers before the final drain and destruction.
    void shutdown() noexcept
    {
        closed_.store(true);
    }

    /// @brief Observe loss without acquiring the output guard.
    [[nodiscard]] emergency_statistics statistics() const noexcept
    {
        return {dropped_.load(), sink_failures_.load()};
    }
};
} // namespace atlas::diagnostics
