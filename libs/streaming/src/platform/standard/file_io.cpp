/** @file
 * @brief SDK-free serial reference backend preserving the asynchronous pump contract.
 */
#include "file_io.hpp"
#include "file_snapshot.hpp"
#include "streamer_state.hpp"

namespace atlas::streaming::detail
{
/// @brief Reference implementation: only its I/O owner may block on a file operation.
class standard_file_io final : public file_io
{
  public:
    /// @brief Produce a ready exact-range result through the standard-library reader.
    std::optional<acquisition> start(const std::shared_ptr<read_operation>& operation,
                                     const asset_source& source) override
    {
        if (const auto* snapshot = std::get_if<file_snapshot>(&source))
        {
            return snapshot_access::read(*snapshot, operation->request, operation->reservation,
                                         operation->options.cancellation, operation->failure_code);
        }

        return read_file_asset(std::get<loose_file_asset>(source), operation->request,
                               operation->reservation, operation->failure_code);
    }

    /// @brief Wait for a persistent wake flag, preventing queue/shutdown notification loss.
    std::optional<file_completion> poll(bool block) noexcept override
    {
        std::unique_lock lock{mutex_};
        if (block)
        {
            changed_.wait(lock,
                          [this]
                          {
                              return notified_;
                          });
        }

        notified_ = false;
        return std::nullopt;
    }

    /// @brief Notify the I/O owner from producers, stop callbacks or shutdown.
    void wake() noexcept override
    {
        const std::lock_guard lock{mutex_};
        notified_ = true;
        changed_.notify_one();
    }

  private:
    /// @brief Protect the persistent wake flag across arbitrary producer threads.
    std::mutex mutex_;
    /// @brief Storage-owner notification, unrelated to the CPU scheduler.
    std::condition_variable changed_;
    /// @brief A wake received before poll must not be lost.
    bool notified_{false};
};

/// @brief Construct the SDK-free implementation selected by CMake.
std::unique_ptr<file_io> make_file_io()
{
    return std::make_unique<standard_file_io>();
}
} // namespace atlas::streaming::detail
