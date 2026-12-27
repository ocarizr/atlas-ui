/** @file @brief Private bounded logger queue, output and flush barrier. */
#pragma once

#include <atlas/diagnostics/logging.hpp>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <threads.h>

namespace atlas::diagnostics::detail
{
/// @brief Check whether any output, or one specific backend, is active on this thread.
bool inside_output(const void* backend = nullptr) noexcept;

/// @brief A queued record owns the bytes underlying all three borrowed views.
struct message
{
    log_record entry{}; ///< Views of the formatted text and its category and message portions.
    std::unique_ptr<char[]> bytes; ///< Text, including the line ending.
    /// @brief Copy producer fields into checked storage, reserving space for the prefix.
    bool assign(log_level level, std::string_view category, std::string_view text) noexcept;
    /// @brief Format the timestamp and metadata on the output thread.
    bool format() noexcept;
};

/// @brief Category names are retained for the lifetime of the queue.
struct category
{
    char bytes[256];                ///< At most 256 bytes, matching the public limit.
    std::size_t size;               ///< Used bytes of the name.
    std::unique_ptr<category> next; ///< Next registered category.
};
} // namespace atlas::diagnostics::detail

namespace atlas::diagnostics
{
/// @brief One backend per logger. Producers exclude each other but never wait for async output.
struct logger::impl
{
    /// @brief Validate rotation capability, allocate the ring and start the worker if needed.
    impl(logging_options configuration, std::shared_ptr<log_output> destination);
    /// @brief Release the queue and registered categories after the worker exits.
    void release_storage() noexcept;
    /// @brief Register a name exactly once, enforcing the user category bound.
    bool admit_category(std::string_view name) noexcept;
    /// @brief Drain admitted records and wait for the flush acknowledgement.
    bool drain(bool stop) noexcept;
    /// @brief Consume queued records, acknowledging the barrier only after the queue drains.
    void consume() noexcept;
    /// @brief Serialize delivery and account for failures on the chosen output thread.
    void deliver(detail::message& record) noexcept;
    /// @brief Contain sink failure on both producer and worker flush paths.
    void flush_output() noexcept;

    const logging_options options;      ///< Immutable admission and rotation limits.
    std::shared_ptr<log_output> output; ///< Optional storage adapter. Null selects stderr.
    std::size_t bytes{};                ///< Successfully written bytes since the last rotation.
    std::unique_ptr<detail::category> categories; ///< Unique names, excluding diagnostics.
    std::size_t category_count{};                 ///< Count of registered names.
    std::atomic<std::uint64_t> submitted{}, filtered{}, written{}, dropped{}, errors{}; ///< Totals.
    std::mutex admission; ///< Protects queue, registration and active lifecycle state.
    std::mutex lifecycle; ///< Orders administrative requests including shutdown.
    std::condition_variable pending, drained; ///< Work and acknowledgement signals.
    std::unique_ptr<detail::message[]> ring;  ///< Worker queue, absent for synchronous delivery.
    std::size_t head{}, size{};               ///< Oldest record and occupied slot count.
    thrd_t worker{};  ///< Joined on shutdown after all admitted messages have drained.
    bool accepting{}; ///< Closed before the final flush.
    bool flushing{};  ///< Reject new submissions until the worker acknowledges this flush.
};
} // namespace atlas::diagnostics
