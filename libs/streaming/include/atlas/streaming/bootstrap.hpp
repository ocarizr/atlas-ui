/**
 * @file
 * @brief Coordinator-only storage before catalog startup and after capture.
 */
#pragma once
#include <atlas/result/result.hpp>
#include <atlas/streaming/asset_streamer.hpp>
#include <cstdint>
#include <filesystem>
#include <stop_token>
#include <string>

namespace atlas::diagnostics
{
class profiler; ///< A capture owned by the composition root.
}

namespace atlas::streaming
{
/// @brief Storage errors reported before parsing any application metadata.
enum class storage_errc : std::uint8_t
{
    wrong_thread,  ///< Blocking storage is forbidden in a job or observer.
    invalid_limit, ///< The requested cap is outside the bootstrap budget.
    missing,       ///< The selected path does not exist.
    not_regular,   ///< A directory, link or special file cannot be a descriptor.
    empty,         ///< Existing metadata must contain at least one byte.
    too_large,     ///< The file exceeded the caller's limit.
    cancelled,     ///< Export stopped before opening its destination.
    io_error       ///< A filesystem operation failed.
};

/// @brief Read a pre-authorized descriptor before a mount exists, capped at 64 KiB.
/// @details The composition root owns path authorization and optional-file policy.
[[nodiscard]] result<std::string, storage_errc> read_bootstrap(const std::filesystem::path& path,
                                                               std::size_t limit);

using setup_read = result<std::shared_ptr<const asset_bytes>,
                          read_errc>; ///< Complete charged bytes or a typed failure.

/// @brief Join a registered read during setup, before any consumer can borrow a worker stack.
/// @details Retain the charged bytes on success. Report admission, acquisition and delivery
/// failures.
[[nodiscard]] setup_read read_for_setup(asset_streamer& storage, read_request request);

/// @brief Export one drained capture. Cancellation is honored until the destination is opened.
/// @details Success includes closing the stream. No durable flush or rotation is implied.
[[nodiscard]] result<void, storage_errc> export_profile(const std::filesystem::path& path,
                                                        const diagnostics::profiler& profile,
                                                        const std::stop_token& cancellation = {});
} // namespace atlas::streaming
