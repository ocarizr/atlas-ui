/**
 * @file
 * @brief Recoverable admission to a caller-owned, fixed-capacity buffer.
 */
#pragma once
#include <atlas/result/result.hpp>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <utility>

namespace atlas::memory
{
/// @brief Distinguish malformed requests, insufficient capacity and temporary contention.
enum class reservation_errc : std::uint8_t
{
    invalid_size = 1,  ///< Requests must fit a positive pointer difference.
    invalid_alignment, ///< Alignment must be a representable power of two.
    exhausted,         ///< Payload and alignment padding cannot fit.
    busy               ///< Another reservation still owns this buffer.
};

/// @brief Preserve request details without retaining storage or formatting an error.
struct reservation_error
{
    reservation_errc code;       ///< Reason for refusal.
    std::size_t requested_bytes; ///< Unmodified request size.
    std::size_t alignment;       ///< Unmodified alignment.
};

/// @brief Exclusive access to raw bytes until destruction, transferable across threads.
class reservation final
{
    friend class reservation_buffer;
    std::span<std::byte> bytes_;     ///< Aligned payload without padding.
    std::atomic<std::size_t>* live_; ///< Only the current owner may release admission.

    /// @brief Only a successful admission can create a new lease.
    reservation(std::span<std::byte> bytes, std::atomic<std::size_t>& live) noexcept
        : bytes_{bytes}, live_{&live}
    {
    }

  public:
    /// @brief Leave the source empty and unable to release a subsequent admission.
    reservation(reservation&& other) noexcept
        : bytes_{std::exchange(other.bytes_, {})}, live_{std::exchange(other.live_, nullptr)}
    {
    }

    /// @brief Return the entire buffer after its last use.
    ~reservation()
    {
        if (live_)
        {
            live_->store(0, std::memory_order_release);
        }
    }

    /// @brief Borrow bytes only while the owning reservation is alive.
    [[nodiscard]] std::span<std::byte> bytes() & noexcept
    {
        return bytes_;
    }
};

/// @brief One outstanding reservation per buffer. Both this object and its exclusively
/// borrowed storage must outlive all reservations and calls.
class reservation_buffer final
{
    std::span<std::byte> storage_;    ///< Fixed storage, never grown or freed here.
    std::atomic<std::size_t> live_{}; ///< Requested payload size, or zero when available.

  public:
    /// @brief Bind preallocated storage without accessing its contents.
    explicit reservation_buffer(std::span<std::byte> storage) noexcept : storage_{storage}
    {
    }

    /// @brief Sample the current payload size, excluding alignment padding.
    [[nodiscard]] std::size_t reserved_bytes() const noexcept
    {
        return live_.load(std::memory_order_relaxed);
    }

    /// @brief Validate size and fit before attempting exclusive admission, without heap fallback.
    [[nodiscard]] result<reservation, reservation_error>
    try_reserve(std::size_t bytes, std::size_t alignment = alignof(std::max_align_t)) noexcept
    {
        /// @brief Both branches own their payload inline.
        using outcome = result<reservation, reservation_error>;
        constexpr auto maximum =
            static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max());
        if (!bytes || bytes > maximum)
        {
            return outcome::failure(
                reservation_error{reservation_errc::invalid_size, bytes, alignment});
        }

        if (!std::has_single_bit(alignment) || alignment > maximum)
        {
            return outcome::failure(
                reservation_error{reservation_errc::invalid_alignment, bytes, alignment});
        }

        auto available = storage_.size();
        void* start = storage_.data();
        if (bytes > available || !std::align(alignment, bytes, start, available))
        {
            return outcome::failure(
                reservation_error{reservation_errc::exhausted, bytes, alignment});
        }

        std::size_t expected = 0;
        if (!live_.compare_exchange_strong(expected, bytes, std::memory_order_acquire,
                                           std::memory_order_relaxed))
        {
            return outcome::failure(reservation_error{reservation_errc::busy, bytes, alignment});
        }

        return outcome::success(reservation{{static_cast<std::byte*>(start), bytes}, live_});
    }
};
} // namespace atlas::memory
