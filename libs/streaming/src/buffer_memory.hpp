/** @file
 * @brief Shared payload allocator and retained-output byte accounting.
 */
#pragma once
#include <atlas/streaming/asset_streamer.hpp>
#include <atomic>

namespace atlas::streaming::detail
{
/// @brief Shared counters and cache-aligned adapter over an injected thread-safe allocator.
class buffer_memory final
{
  public:
    /// @brief Own the upstream payload resource independently of the streamer lifetime.
    explicit buffer_memory(buffer_provider upstream);
    /// @brief Refuse over-budget reservations without changing either counter.
    [[nodiscard]] bool reserve(std::size_t size, std::size_t limit) noexcept;
    /// @brief Release one reservation when its last operation/output owner disappears.
    void release(std::size_t size) noexcept;
    /// @brief Concurrently reserved output bytes.
    std::atomic<std::size_t> resident{0};
    /// @brief Highest observed byte reservation.
    std::atomic<std::size_t> peak{0};

    buffer_provider provider; ///< Retained checked allocator.
};

/// @brief Reservation lifetime shared by the accepted read and its output buffer.
struct buffer_reservation
{
    /// @brief Release the charged bytes after both read and retained-output ownership end.
    ~buffer_reservation();
    /// @brief Shared allocator/counters retained beyond streamer destruction if necessary.
    std::shared_ptr<buffer_memory> memory;
    /// @brief Exact output bytes charged by this read.
    std::size_t size{0};
};

/// @brief Reserve output bytes with exception-safe metadata allocation.
std::shared_ptr<buffer_reservation> reserve_buffer(const std::shared_ptr<buffer_memory>& memory,
                                                   std::size_t size, std::size_t limit);
/// @brief Allocate one exact-size vector, retaining its allocator and byte reservation.
std::shared_ptr<asset_bytes>
allocate_buffer(const std::shared_ptr<buffer_reservation>& reservation);
/// @brief Allocate an exact extent within a larger reservation reused by sequential transfers.
std::shared_ptr<asset_bytes> allocate_buffer(const std::shared_ptr<buffer_reservation>& reservation,
                                             std::size_t extent);
} // namespace atlas::streaming::detail
